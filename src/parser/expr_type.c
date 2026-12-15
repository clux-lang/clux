#include "parser/expression.h"
#include "core/error.h"
#include "core/location.h"
#include "parser/expression_internal.h"
#include "parser/lexer.h"
#include "parser/node.h"
#include "parser/node_binary.h"
#include "parser/node_symbol.h"
#include "parser/parser.h"
#include <string.h>

/* 指针类型前缀 *<postfix>。操作数只取后缀层，因此 *a.b 解析为 *(a.b)，
   而 *a * b 解析为 (*a) * b。复用一元节点形态：LEFT 为 NULL，
   SYMBOL 存 '*'，RIGHT 存操作数。递归调用自身所在的值层，支持 **T。 */
static node_t *read_pointer(allocator_t *allocator, parser_t *parser) {
  token_t *token = parser_peek_token(parser);
  if (!token_is(token, CLUX_TOKEN_SYMBOL, "*")) {
    return NULL;
  }
  location_t star_loc = *token_get_location(token);
  parser_next(parser); /* '*' */

  node_t *expr = create_binary_node(allocator);
  node_t *symbol = create_symbol_node(allocator);
  node_set_location(symbol, &star_loc);
  binary_node_set_symbol(expr, symbol);
  node_set_location_span(expr, &star_loc, &star_loc);

  size_t after_star = parser_get_position(parser);
  parser_skip_trivia(parser);
  node_t *operand = parser_read_expr_postfix(allocator, parser);
  if (!operand) {
    /* 容错：缺操作数仍返回不完整的节点（RIGHT 为 NULL）。 */
    location_t loc = expression_error_location(parser, &star_loc);
    parser_set_position(parser, after_star);
    parser_push_error(
        parser, create_error(allocator, &loc, "expected expression after '*'"));
    return expr;
  }
  binary_node_set_right(expr, operand);
  node_set_location_span(expr, &star_loc, node_get_location(operand));
  return expr;
}

/* 类型修饰前缀 const / volatile <postfix>（白皮书 §2.3）。
   与指针前缀同构：操作数只取后缀层，因此 const *T 解析为 const (*T)，
   而 const T * x 解析为 (const T) * x。复用一元节点形态：LEFT 为 NULL，
   SYMBOL 存修饰关键字，RIGHT 存操作数。操作数与指针前缀一致只取后缀层，
   因此 const a.b 解析为 const (a.b)；后缀层会回到值层，支持
   const volatile T 这类叠加。 */
static node_t *read_qualifier(allocator_t *allocator, parser_t *parser) {
  token_t *token = parser_peek_token(parser);
  if (!token_is(token, CLUX_TOKEN_KEYWORD, "const") &&
      !token_is(token, CLUX_TOKEN_KEYWORD, "volatile")) {
    return NULL;
  }
  location_t keyword_loc = *token_get_location(token);
  node_t *symbol = create_symbol_node(allocator);
  node_set_location(symbol, &keyword_loc);
  parser_next(parser); /* const / volatile */

  node_t *expr = create_binary_node(allocator);
  binary_node_set_symbol(expr, symbol);
  node_set_location_span(expr, &keyword_loc, &keyword_loc);

  size_t after_keyword = parser_get_position(parser);
  parser_skip_trivia(parser);
  node_t *operand = parser_read_expr_postfix(allocator, parser);
  if (!operand) {
    /* 容错：缺操作数仍返回不完整的节点（RIGHT 为 NULL）。 */
    location_t loc = expression_error_location(parser, &keyword_loc);
    parser_set_position(parser, after_keyword);
    parser_push_error(
        parser,
        create_error(allocator, &loc, "expected expression after qualifier"));
    return expr;
  }
  binary_node_set_right(expr, operand);
  node_set_location_span(expr, &keyword_loc, node_get_location(operand));
  return expr;
}

/* 前缀符号文本判定：符号语义由 location 指向的源码文本决定
   （节点头注释），按区间长度 + 文本比较（同 unparse 的 up_sym_is 模式）。 */
static bool sym_text_is(node_t *symbol, const char *text, size_t len) {
  if (!symbol) {
    return false;
  }
  const location_t *loc = node_get_location(symbol);
  if (!loc || !loc->begin.offset || !loc->end.offset ||
      loc->end.offset < loc->begin.offset) {
    return false;
  }
  return (size_t)(loc->end.offset - loc->begin.offset) == len &&
         memcmp(loc->begin.offset, text, len) == 0;
}

static bool sym_is_out(node_t *symbol) {
  return sym_text_is(symbol, "out", 3);
}

/* out 前缀节点判定：read_out 的产物形态——复用一元二元节点形态，
   LEFT 为 NULL，SYMBOL 存 'out'，RIGHT 存操作数。 */
static bool node_is_out_prefix(node_t *expr) {
  return expr && node_get_kind(expr) == CLUX_NODE_EXPR_BINARY &&
         binary_node_get_left(expr) == NULL &&
         sym_is_out(binary_node_get_symbol(expr));
}

/* 类型表达式根节点是否为直接 out 前缀（US202612150001 R4）：
   只看根节点，供形参位报错判定——`out T` 命中，`*out T` 根是
   指针前缀不误伤。 */
bool parser_type_root_is_out(node_t *expr) {
  return expr && node_get_kind(expr) == CLUX_NODE_EXPR_BINARY &&
         binary_node_get_left(expr) == NULL &&
         sym_is_out(binary_node_get_symbol(expr));
}

/* 类型表达式是否含 out（前缀链递归）：字段位与容器元素位的
   位置封闭集门禁（delta-spec §5.17 规则 8）。
   只沿前缀链走（LEFT 缺失的二元节点），不深入数组/tuple 等
   组合节点——它们的元素位门禁在各自解析点就地执行。 */
bool parser_type_chain_contains_out(node_t *expr) {
  for (node_t *cur = expr; cur;) {
    if (node_is_out_prefix(cur)) {
      return true;
    }
    if (node_get_kind(cur) != CLUX_NODE_EXPR_BINARY ||
        binary_node_get_left(cur) != NULL) {
      return false;
    }
    cur = binary_node_get_right(cur);
  }
  return false;
}

/* 容器元素位门禁（规则 8）：slice/[N]T/tuple 元素禁止 out，
   诊断文案见 delta-design §3.3，节点仍完整挂接（容错惯例）。 */
static void
check_element_out(allocator_t *allocator, parser_t *parser, node_t *element) {
  if (!parser_type_chain_contains_out(element)) {
    return;
  }
  location_t loc = *node_get_location(element);
  parser_push_error(
      parser,
      create_error(allocator, &loc, "out is not allowed in this position"));
}

/* 切片类型前缀 []<postfix>（白皮书 §2.4）。
   与指针/修饰前缀同构：操作数只取后缀层，因此 []a.b 解析为 [](a.b)，
   []T * x 解析为 ([]T) * x。复用一元节点形态：LEFT 为 NULL，
   SYMBOL 存 '[]'，RIGHT 存操作数。
   `[` 后必须紧跟 `]` 才构成切片类型；否则不消费任何 token 并返回 NULL，
   把 `[` 留给调用方（数组类型 [N]T 等将来在此扩展）。 */
static node_t *read_slice_type(allocator_t *allocator, parser_t *parser) {
  token_t *open = parser_peek_token(parser);
  if (!token_is(open, CLUX_TOKEN_SYMBOL, "[")) {
    return NULL;
  }
  token_t *close = peek_token_at(parser, 1);
  if (!token_is(close, CLUX_TOKEN_SYMBOL, "]")) {
    return NULL;
  }
  location_t bracket_loc = *token_get_location(open);
  bracket_loc.end = token_get_location(close)->end;
  node_t *symbol = create_symbol_node(allocator);
  node_set_location(symbol, &bracket_loc);
  parser_next(parser); /* '[' */
  parser_next(parser); /* ']' */

  node_t *expr = create_binary_node(allocator);
  binary_node_set_symbol(expr, symbol);
  node_set_location_span(expr, &bracket_loc, &bracket_loc);

  size_t after_bracket = parser_get_position(parser);
  parser_skip_trivia(parser);
  node_t *operand = parser_read_expr_postfix(allocator, parser);
  if (!operand) {
    /* 容错：缺操作数仍返回不完整的节点（RIGHT 为 NULL）。 */
    location_t loc = expression_error_location(parser, &bracket_loc);
    parser_set_position(parser, after_bracket);
    parser_push_error(
        parser,
        create_error(allocator, &loc, "expected expression after '[]'"));
    return expr;
  }
  check_element_out(allocator, parser, operand);
  binary_node_set_right(expr, operand);
  node_set_location_span(expr, &bracket_loc, node_get_location(operand));
  return expr;
}

/* 数组类型前缀 [<expr>]<postfix>（白皮书 §2.4）。
   长度是任意表达式（走顶层入口，因此 a + 1、N * 2 等都合法），元素只取
   后缀层，因此 [4]T * x 解析为 ([4]T) * x。
   复用二元节点形态：LEFT 存长度，SYMBOL 存 '[]'（区间跨越方括号），
   RIGHT 存元素。切片类型 []T 的 LEFT 为 NULL，两者靠 LEFT 是否缺失区分。
   调用方保证 `[]` 已由 read_slice_type 消费，因此这里 `[` 后必有长度。 */
static node_t *read_array_type(allocator_t *allocator, parser_t *parser) {
  token_t *open = parser_peek_token(parser);
  if (!token_is(open, CLUX_TOKEN_SYMBOL, "[")) {
    return NULL;
  }
  location_t open_loc = *token_get_location(open);
  parser_next(parser); /* '[' */
  parser_skip_trivia(parser);

  node_t *expr = create_binary_node(allocator);
  node_set_location_span(expr, &open_loc, &open_loc);

  node_t *length = parser_read_expr(allocator, parser);
  if (!length) {
    location_t loc = expression_error_location(parser, &open_loc);
    parser_push_error(
        parser,
        create_error(allocator, &loc, "expected expression in array length"));
  } else {
    binary_node_set_left(expr, length);
    node_set_location_span(expr, &open_loc, node_get_location(length));
  }
  parser_skip_trivia(parser);

  /* 方括号区间：'[' 起点 .. ']' 终点。 */
  location_t bracket_loc = open_loc;
  token_t *token = parser_peek_token(parser);
  if (token_is(token, CLUX_TOKEN_SYMBOL, "]")) {
    bracket_loc.end = token_get_location(token)->end;
    parser_next(parser); /* ']' */
  } else {
    const location_t *end_loc = length ? node_get_location(length) : &open_loc;
    location_t loc = expression_error_location(parser, end_loc);
    parser_push_error(
        parser,
        create_error(allocator, &loc, "expected ']' to close array type"));
    bracket_loc.end = end_loc->end;
  }
  node_t *symbol = create_symbol_node(allocator);
  node_set_location(symbol, &bracket_loc);
  binary_node_set_symbol(expr, symbol);
  node_set_location_span(expr, &open_loc, &bracket_loc);

  size_t after_bracket = parser_get_position(parser);
  parser_skip_trivia(parser);
  node_t *element = parser_read_expr_postfix(allocator, parser);
  if (!element) {
    /* 容错：缺元素仍返回不完整的节点（RIGHT 为 NULL）。 */
    location_t loc = expression_error_location(parser, &bracket_loc);
    parser_set_position(parser, after_bracket);
    parser_push_error(
        parser,
        create_error(allocator, &loc, "expected expression after array type"));
    return expr;
  }
  check_element_out(allocator, parser, element);
  binary_node_set_right(expr, element);
  node_set_location_span(expr, &open_loc, node_get_location(element));
  return expr;
}

/* 元组类型 <T, U, ...>（白皮书 §2.2）。
   元素只取后缀层，逗号分隔，数量可变，也可为空（<>）。
   每个元素都可以是 rest 表达式，因此 <...Ts> 合法；孤立 `...` 由语义阶段报错。
   `<<` / `>>` 不在词法表中，嵌套元组的 <a, <b>>> 逐层各消费一个 '>'。
   元素从下标 0 起，children 长度 = 元素个数。 */
static node_t *read_tuple_type(allocator_t *allocator, parser_t *parser) {
  token_t *token = parser_peek_token(parser);
  if (!token_is(token, CLUX_TOKEN_SYMBOL, "<")) {
    return NULL;
  }
  location_t open_loc = *token_get_location(token);
  parser_next(parser); /* '<' */
  parser_skip_trivia(parser);

  node_t *expr = create_tuple_node(allocator);
  node_set_location_span(expr, &open_loc, &open_loc);
  const location_t *end_loc = &open_loc;

  token = parser_peek_token(parser);
  if (token_is(token, CLUX_TOKEN_SYMBOL, ">")) {
    /* 空元组 <> */
    end_loc = token_get_location(token);
    parser_next(parser);
    node_set_location_span(expr, &open_loc, end_loc);
    return expr;
  }

  for (;;) {
    /* 每个元素都可能是 rest 表达式。 */
    node_t *elem = parser_read_expr_rest(allocator, parser);
    if (!elem) {
      elem = parser_read_expr_postfix(allocator, parser);
    }
    if (!elem) {
      location_t loc = expression_error_location(parser, end_loc);
      parser_push_error(
          parser,
          create_error(allocator, &loc, "expected expression in tuple type"));
      break;
    }
    check_element_out(allocator, parser, elem);
    tuple_node_add_elem(expr, elem);
    end_loc = node_get_location(elem);
    parser_skip_trivia(parser);
    token = parser_peek_token(parser);
    if (!token_is(token, CLUX_TOKEN_SYMBOL, ",")) {
      break;
    }
    parser_next(parser); /* ',' */
    parser_skip_trivia(parser);
  }

  token = parser_peek_token(parser);
  if (token_is(token, CLUX_TOKEN_SYMBOL, ">")) {
    end_loc = token_get_location(token);
    parser_next(parser);
  } else {
    location_t loc = expression_error_location(parser, end_loc);
    parser_push_error(
        parser,
        create_error(allocator, &loc, "expected '>' to close tuple type"));
  }
  node_set_location_span(expr, &open_loc, end_loc);
  return expr;
}

/* optional 类型前缀 ?<postfix>（白皮书 §2.5）。
   与指针/修饰前缀同构：操作数只取后缀层，因此 ?a.b 解析为 ?(a.b)，
   ?T * x 解析为 (?T) * x。复用一元节点形态：LEFT 为 NULL，SYMBOL 存 '?'，
   RIGHT 存操作数。后缀层会回到值层，支持 ??T 与 ?[]u8 这类叠加。
   `?` 在值位置才是指类型前缀；三元运算符的 `?` 出现在左操作数之后，
   由三元层消费，两者不冲突。 */
static node_t *read_optional_type(allocator_t *allocator, parser_t *parser) {
  token_t *token = parser_peek_token(parser);
  if (!token_is(token, CLUX_TOKEN_SYMBOL, "?")) {
    return NULL;
  }
  location_t question_loc = *token_get_location(token);
  node_t *symbol = create_symbol_node(allocator);
  node_set_location(symbol, &question_loc);
  parser_next(parser); /* '?' */

  node_t *expr = create_binary_node(allocator);
  binary_node_set_symbol(expr, symbol);
  node_set_location_span(expr, &question_loc, &question_loc);

  size_t after_question = parser_get_position(parser);
  parser_skip_trivia(parser);
  node_t *operand = parser_read_expr_postfix(allocator, parser);
  if (!operand) {
    /* 容错：缺操作数仍返回不完整的节点（RIGHT 为 NULL）。 */
    location_t loc = expression_error_location(parser, &question_loc);
    parser_set_position(parser, after_question);
    parser_push_error(
        parser, create_error(allocator, &loc, "expected expression after '?'"));
    return expr;
  }
  binary_node_set_right(expr, operand);
  node_set_location_span(expr, &question_loc, node_get_location(operand));
  return expr;
}

/* out 类型前缀 out <postfix>（US202612150001 delta-spec §5.17）：TDZ 的
   类型化包装。与修饰前缀同构：操作数只取后缀层，因此 out T * x 解析为
   (out T) * x；后缀层回到值层，支持 out ?T 形态。*out T 由指针前缀的
   操作数经值层回到本函数自然形成；out 直接叠加指针前缀（out *T 整体
   形态）按新裁决删除——规则 1 在此报 out-position 诊断（文案见
   delta-design §3.3），节点仍完整挂接（容错惯例）。叠加禁止（规则 8）：
   out out T 在此报同款诊断。 */
static node_t *read_out(allocator_t *allocator, parser_t *parser) {
  token_t *token = parser_peek_token(parser);
  if (!token_is(token, CLUX_TOKEN_KEYWORD, "out")) {
    return NULL;
  }
  location_t keyword_loc = *token_get_location(token);
  node_t *symbol = create_symbol_node(allocator);
  node_set_location(symbol, &keyword_loc);
  parser_next(parser); /* out */

  node_t *expr = create_binary_node(allocator);
  binary_node_set_symbol(expr, symbol);
  node_set_location_span(expr, &keyword_loc, &keyword_loc);

  size_t after_keyword = parser_get_position(parser);
  parser_skip_trivia(parser);
  node_t *operand = parser_read_expr_postfix(allocator, parser);
  if (!operand) {
    /* 容错：缺操作数仍返回不完整的节点（RIGHT 为 NULL）。 */
    location_t loc = expression_error_location(parser, &keyword_loc);
    parser_set_position(parser, after_keyword);
    parser_push_error(
        parser,
        create_error(allocator, &loc, "expected expression after 'out'"));
    return expr;
  }
  if (node_is_out_prefix(operand)) {
    /* out 不叠加：out out T —— 位置违约诊断（规则 8）。 */
    location_t loc = expression_error_location(parser, &keyword_loc);
    parser_push_error(
        parser,
        create_error(allocator, &loc, "out is not allowed in this position"));
  }
  /* 规则 1（US202612150001）：out 与指针前缀直接叠加即旧义务通道整形态
     out *T——parser 不再承载该形态，正身是 *out T（指针前缀操作数经值层
     回到本函数形成）。位置违约诊断（delta-design §3.3）。 */
  if (node_get_kind(operand) == CLUX_NODE_EXPR_BINARY &&
      binary_node_get_left(operand) == NULL &&
      sym_text_is(binary_node_get_symbol(operand), "*", 1)) {
    location_t loc = expression_error_location(parser, &keyword_loc);
    parser_push_error(
        parser,
        create_error(allocator, &loc, "out is not allowed in this position"));
  }
  binary_node_set_right(expr, operand);
  node_set_location_span(expr, &keyword_loc, node_get_location(operand));
  return expr;
}

/* 类型前缀层：指针、类型修饰、out、切片、数组、元组、optional。
   这些构造在语法阶段与普通表达式同级，统一由值表达式层调用。
   按固定顺序尝试，命中即返回。 */
node_t *parser_read_expr_type(allocator_t *allocator, parser_t *parser) {
  node_t *node = read_pointer(allocator, parser);
  if (node) {
    return node;
  }
  node = read_qualifier(allocator, parser);
  if (node) {
    return node;
  }
  node = read_out(allocator, parser);
  if (node) {
    return node;
  }
  node = read_slice_type(allocator, parser);
  if (node) {
    return node;
  }
  node = read_array_type(allocator, parser);
  if (node) {
    return node;
  }
  node = read_tuple_type(allocator, parser);
  if (node) {
    return node;
  }
  return read_optional_type(allocator, parser);
}
