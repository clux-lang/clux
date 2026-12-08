#include "parser/expression.h"
#include "core/error.h"
#include "core/location.h"
#include "parser/decorator.h"
#include "parser/expression_internal.h"
#include "parser/lexer.h"
#include "parser/literal.h"
#include "parser/node.h"
#include "parser/node_class_member.h"
#include "parser/node_field.h"
#include "parser/node_implements.h"
#include "parser/node_struct_decl.h"
#include "parser/node_struct_member.h"
#include "parser/node_stmt_var.h"
#include "parser/node_symbol.h"
#include "parser/parser.h"
#include "parser/statement.h"

/* 嵌入成员 ...Base;（白皮书 §3.5）。
   调用前当前 token 必须是 '...'。类型只取后缀层，避免把后续 ';' 或
   成员分隔符当作运算符吃掉。出错时返回不完整节点并 push_error。 */
static node_t *read_embed(allocator_t *allocator, parser_t *parser) {
  token_t *token = parser_peek_token(parser);
  location_t begin_loc = *token_get_location(token);
  parser_next(parser); /* '...' */
  parser_skip_trivia(parser);

  node_t *node = create_struct_embed_node(allocator);
  node_set_location(node, &begin_loc);

  node_t *type = parser_read_expr_postfix(allocator, parser);
  if (!type) {
    location_t loc = expression_error_location(parser, &begin_loc);
    parser_push_error(
        parser,
        create_error(allocator, &loc, "expected embedded type after '...'"));
    return node;
  }
  struct_embed_node_set_type(node, type);
  node_set_location_span(node, &begin_loc, node_get_location(type));
  parser_skip_trivia(parser);

  location_t loc = *node_get_location(node);
  token = parser_peek_token(parser);
  if (token_is(token, CLUX_TOKEN_SYMBOL, ";")) {
    loc.end = token_get_location(token)->end;
    parser_next(parser);
  } else {
    location_t err = expression_error_location(parser, node_get_location(node));
    parser_push_error(
        parser,
        create_error(allocator, &err, "expected ';' after embedded type"));
  }
  loc.filename = parser_get_filename(parser);
  node_set_location(node, &loc);
  return node;
}

/* struct/class 成员：字段、嵌入，或带装饰器的字段/var/func 语句。
   调用前当前 token 不一定是成员起始，不是时返回 NULL 且游标不动。
   字段与嵌入的 ';' 由成员列表统一消费（嵌入在本函数内消费）。
   能力开关（delta-design §2.1 同构语法能力开关模式）：
   - allow_method_member：是否收方法形态（func/cfunc）；
   - is_class：class 体——收 pub 前缀与 type 子类型成员，
     且成员统一包装为 CLASS_MEMBER（PUB 槽 + MEMBER 槽）。 */
static node_t *read_member(allocator_t *allocator,
                           parser_t *parser,
                           bool allow_method_member,
                           bool is_class) {
  token_t *token = parser_peek_token(parser);
  node_t *pub = NULL;
  if (is_class && token_is(token, CLUX_TOKEN_KEYWORD, "pub")) {
    location_t pub_loc = *token_get_location(token);
    pub = create_symbol_node(allocator);
    node_set_location(pub, &pub_loc);
    parser_next(parser); /* pub */
    parser_skip_trivia(parser);
    token = parser_peek_token(parser);
  }

  node_t *member = NULL;
  if (token_is(token, CLUX_TOKEN_SYMBOL, "...")) {
    member = read_embed(allocator, parser);
  } else if (parser_peek_decorator(parser)) {
    token_t *keyword = parser_peek_token_after_decorators(parser);
    if (token_is(keyword, CLUX_TOKEN_KEYWORD, "func") ||
        token_is(keyword, CLUX_TOKEN_KEYWORD, "cfunc")) {
      member = parser_read_stmt_func(allocator, parser);
      if (!allow_method_member) {
        /* #420 门禁收死：struct 是纯数据记录（delta-spec 5.16），
           方法形态不再收留——仍解析整段以保错误恢复。 */
        location_t loc =
            expression_error_location(parser, node_get_location(member));
        parser_push_error(
            parser,
            create_error(allocator,
                         &loc,
                         "struct cannot declare methods; use 'class'"));
      }
    } else if (token_is(keyword, CLUX_TOKEN_KEYWORD, "var")) {
      member = parser_read_stmt_var(allocator, parser);
      if (!allow_method_member) {
        location_t loc =
            expression_error_location(parser, node_get_location(member));
        parser_push_error(
            parser,
            create_error(allocator,
                         &loc,
                         "struct cannot declare attributes; use 'class'"));
      }
    } else if (is_class && token_is(keyword, CLUX_TOKEN_KEYWORD, "type")) {
      member = parser_read_stmt_type(allocator, parser);
    } else {
      /* 其余情况按带装饰器的字段处理。 */
      member = parser_read_field(allocator, parser, true);
    }
  } else if (token_is(token, CLUX_TOKEN_KEYWORD, "func") ||
             token_is(token, CLUX_TOKEN_KEYWORD, "cfunc")) {
    member = parser_read_stmt_func(allocator, parser);
    if (!allow_method_member) {
      location_t loc =
          expression_error_location(parser, node_get_location(member));
      parser_push_error(
          parser,
          create_error(allocator,
                       &loc,
                       "struct cannot declare methods; use 'class'"));
    }
  } else if (token_is(token, CLUX_TOKEN_KEYWORD, "var")) {
    member = parser_read_stmt_var(allocator, parser);
    if (!allow_method_member) {
      location_t loc =
          expression_error_location(parser, node_get_location(member));
      parser_push_error(
          parser,
          create_error(allocator,
                       &loc,
                       "struct cannot declare attributes; use 'class'"));
    }
  } else if (is_class && token_is(token, CLUX_TOKEN_KEYWORD, "type")) {
    member = parser_read_stmt_type(allocator, parser);
  } else if (token && token_get_kind(token) == CLUX_TOKEN_IDENTIFIER) {
    member = parser_read_field(allocator, parser, true);
  }

  if (!is_class) {
    return member;
  }
  /* 属性（var 成员）是类型命名空间全局值，必须有初始化器——
     无值可注册即报错；实例字段须用无 var 形态 `x: i32;`。 */
  if (member && node_get_kind(member) == CLUX_NODE_STMT_VAR &&
      !stmt_var_node_get_value(member)) {
    location_t loc =
        expression_error_location(parser, node_get_location(member));
    parser_push_error(parser,
                      create_error(allocator,
                                   &loc,
                                   "class attribute requires an initializer"));
  }
  if (!member && !pub) {
    return NULL; /* 不是成员起始，游标不动。 */
  }
  if (pub && !member) {
    location_t loc = expression_error_location(parser, node_get_location(pub));
    parser_push_error(
        parser,
        create_error(allocator, &loc, "expected class member after 'pub'"));
  }
  /* class：成员统一包装，pub 标志只落包装层，不侵入共享节点。 */
  node_t *wrapper = create_class_member_node(allocator);
  class_member_node_set_member(wrapper, member);
  if (pub) {
    class_member_node_set_pub(wrapper, pub);
  }
  if (member) {
    node_set_location_span(wrapper,
                           pub ? node_get_location(pub)
                               : node_get_location(member),
                           node_get_location(member));
  } else {
    node_set_location(wrapper, node_get_location(pub));
  }
  return wrapper;
}

/* 跳到下一个 ';' 或 '}'；遇到 ';' 时消费它。用于字段错误后的恢复。 */
static void skip_to_field_boundary(parser_t *parser) {
  for (;;) {
    token_t *token = parser_peek_token(parser);
    if (!token || token_is(token, CLUX_TOKEN_SYMBOL, ";") ||
        token_is(token, CLUX_TOKEN_SYMBOL, "}")) {
      break;
    }
    parser_next(parser);
  }
  token_t *token = parser_peek_token(parser);
  if (token && token_is(token, CLUX_TOKEN_SYMBOL, ";")) {
    parser_next(parser);
    parser_skip_trivia(parser);
  }
}

/* 成员列表 { member ... }。当前 token 必须是 '{'。
   字段以 ';' 结尾；var 语句自带 ';'；func 语句自带函数体；
   嵌入在本函数内消费自己的 ';'。is_class 时 children 为
   CLASS_MEMBER 包装节点，否则为裸成员节点（struct 侧零变化）。 */
static node_t *read_members(allocator_t *allocator,
                            parser_t *parser,
                            bool allow_method_member,
                            bool is_class) {
  token_t *token = parser_peek_token(parser);
  location_t open_loc = *token_get_location(token);
  parser_next(parser); /* '{' */
  parser_skip_trivia(parser);

  node_t *node = is_class ? create_class_members_node(allocator)
                          : create_struct_members_node(allocator);
  node_set_location_span(node, &open_loc, &open_loc);
  const location_t *end_loc = &open_loc;

  for (;;) {
    token = parser_peek_token(parser);
    if (!token) {
      location_t loc = expression_error_location(parser, end_loc);
      parser_push_error(
          parser,
          create_error(allocator,
                       &loc,
                       is_class ? "expected '}' to close class body"
                                : "expected '}' to close struct body"));
      break;
    }
    if (token_is(token, CLUX_TOKEN_SYMBOL, "}")) {
      end_loc = token_get_location(token);
      parser_next(parser);
      break;
    }
    node_t *member =
        read_member(allocator, parser, allow_method_member, is_class);
    if (!member) {
      location_t loc = expression_error_location(parser, end_loc);
      parser_push_error(parser,
                        create_error(allocator,
                                     &loc,
                                     is_class ? "expected class member"
                                              : "expected struct member"));
      parser_next(parser);
      continue;
    }
    if (is_class) {
      class_members_node_add_member(node, member);
    } else {
      struct_members_node_add_member(node, member);
    }
    end_loc = node_get_location(member);
    parser_skip_trivia(parser);

    /* class 成员剥掉包装层再按形态分派；struct 直接用裸成员。 */
    node_t *inner = is_class ? class_member_node_get_member(member) : member;
    if (!inner || node_get_kind(inner) != CLUX_NODE_FIELD) {
      continue;
    }
    /* 字段以 ';' 严格结尾。 */
    if (!field_node_get_name(inner)) {
      location_t loc = expression_error_location(parser, end_loc);
      parser_push_error(
          parser,
          create_error(allocator,
                       &loc,
                       is_class ? "expected field name in class body"
                                : "expected field name in struct body"));
      skip_to_field_boundary(parser);
      continue;
    }
    token = parser_peek_token(parser);
    if (token_is(token, CLUX_TOKEN_SYMBOL, ";")) {
      end_loc = token_get_location(token);
      parser_next(parser);
      parser_skip_trivia(parser);
      continue;
    }
    location_t loc = expression_error_location(parser, end_loc);
    parser_push_error(
        parser, create_error(allocator, &loc, "expected ';' after field"));
    skip_to_field_boundary(parser);
  }
  node_set_location_span(node, &open_loc, end_loc);
  return node;
}

/* struct 成员列表入口：#420 门禁收死——struct 是纯数据记录，只收
   数据字段与 `...` 嵌入 struct；方法/属性形态在 read_member 内报错
   （仍解析整段保错误恢复）。 */
node_t *parser_read_struct_members(allocator_t *allocator, parser_t *parser) {
  return read_members(allocator, parser, false, false);
}

/* class 成员列表入口：全成员形态 + pub 前缀 + CLASS_MEMBER 包装。 */
node_t *parser_read_class_members(allocator_t *allocator, parser_t *parser) {
  return read_members(allocator, parser, true, true);
}

/* 接口列表 implements I[S] & J[S]（白皮书 §3.5）。当前 token 必须是
   implements 关键字。接口类型只取后缀层，避免把 '&' 当作位与运算符吃掉。
   struct 与 class 声明共用，经 expression_internal.h 导出。 */
node_t *parser_read_implements(allocator_t *allocator, parser_t *parser) {
  token_t *keyword = parser_peek_token(parser);
  location_t begin_loc = *token_get_location(keyword);
  parser_next(parser); /* implements */
  parser_skip_trivia(parser);

  node_t *node = create_implements_node(allocator);
  node_set_location_span(node, &begin_loc, &begin_loc);
  for (;;) {
    node_t *type = parser_read_expr_postfix(allocator, parser);
    if (!type) {
      location_t loc = expression_error_location(parser, &begin_loc);
      parser_push_error(
          parser,
          create_error(
              allocator, &loc, "expected interface type after 'implements'"));
      break;
    }
    implements_node_add_type(node, type);
    node_set_location_span(node, &begin_loc, node_get_location(type));
    parser_skip_trivia(parser);
    token_t *token = parser_peek_token(parser);
    if (!token_is(token, CLUX_TOKEN_SYMBOL, "&")) {
      break;
    }
    parser_next(parser); /* '&' */
    parser_skip_trivia(parser);
  }
  return node;
}

/* 结构体声明 struct Name [generics]? [implements ...]? { members }
   （白皮书 §3.5）。装饰器属于外层语句（stmt_struct），本函数只解析声明。
   与 func_decl / union / enum 一样不是前导可判定的：首 token 是 struct 时
   必然是声明，任何不匹配都是硬错误。调用前当前 token 必须是 struct。
   出错时按容错约定返回不完整节点并 push_error，不返回 NULL。 */
node_t *parser_read_expr_struct_decl(allocator_t *allocator, parser_t *parser) {
  token_t *token = parser_peek_token(parser);
  if (!token_is(token, CLUX_TOKEN_KEYWORD, "struct")) {
    return NULL;
  }
  location_t keyword_loc = *token_get_location(token);
  node_t *keyword = create_symbol_node(allocator);
  node_set_location(keyword, &keyword_loc);
  parser_next(parser); /* struct */
  parser_skip_trivia(parser);

  node_t *node = create_struct_decl_node(allocator);
  struct_decl_node_set_keyword(node, keyword);
  node_set_location_span(node, &keyword_loc, &keyword_loc);
  const location_t *end_loc = &keyword_loc;

  /* 结构体名。 */
  node_t *name = parser_read_literal_identifier(allocator, parser);
  if (!name) {
    location_t loc = expression_error_location(parser, end_loc);
    parser_push_error(
        parser, create_error(allocator, &loc, "expected name after 'struct'"));
    return node;
  }
  struct_decl_node_set_name(node, name);
  end_loc = node_get_location(name);
  node_set_location_span(node, &keyword_loc, end_loc);
  parser_skip_trivia(parser);

  /* 泛型参数列表 [T, U]（可选）。 */
  token = parser_peek_token(parser);
  if (token_is(token, CLUX_TOKEN_SYMBOL, "[")) {
    node_t *generics = parser_read_func_decl_generics(allocator, parser);
    struct_decl_node_set_generics(node, generics);
    end_loc = node_get_location(generics);
    node_set_location_span(node, &keyword_loc, end_loc);
    parser_skip_trivia(parser);
    token = parser_peek_token(parser);
  }

  /* implements 列表（可选）。 */
  if (token_is(token, CLUX_TOKEN_KEYWORD, "implements")) {
    node_t *implements = parser_read_implements(allocator, parser);
    struct_decl_node_set_implements(node, implements);
    end_loc = node_get_location(implements);
    node_set_location_span(node, &keyword_loc, end_loc);
    parser_skip_trivia(parser);
    token = parser_peek_token(parser);
  }

  /* 无体 struct（';' 直接收尾）= 类型前向声明（L 批，delta-spec 5.14
     规则 4）。名字已解析完毕，此处 ';' 无歧义。 */
  if (token_is(token, CLUX_TOKEN_SYMBOL, ";")) {
    end_loc = token_get_location(token);
    parser_next(parser); /* ';' */
    node_set_location_span(node, &keyword_loc, end_loc);
    return node; /* body 保持 NULL = 前向声明。 */
  }

  /* 成员列表。 */
  if (!token_is(token, CLUX_TOKEN_SYMBOL, "{")) {
    location_t loc = expression_error_location(parser, end_loc);
    parser_push_error(
        parser,
        create_error(allocator, &loc, "expected '{' to start struct body"));
    return node;
  }
  node_t *body = parser_read_struct_members(allocator, parser);
  struct_decl_node_set_body(node, body);
  node_set_location_span(node, &keyword_loc, node_get_location(body));
  return node;
}
