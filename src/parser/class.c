#include "core/error.h"
#include "core/location.h"
#include "parser/expression.h"
#include "parser/expression_internal.h"
#include "parser/lexer.h"
#include "parser/literal.h"
#include "parser/node.h"
#include "parser/node_class_decl.h"
#include "parser/node_symbol.h"
#include "parser/parser.h"

/* 类声明 class Name [generics]? [extends Type]? [implements ...]? { members }
   （delta-spec §5.16.1）。装饰器属于外层语句（stmt_class），本函数只解析声明。
   与 struct 声明一样不是前导可判定的：首 token 是 class 时必然是声明，
   任何不匹配都是硬错误。调用前当前 token 必须是 class。
   出错时按容错约定返回不完整节点并 push_error，不返回 NULL。 */
node_t *parser_read_expr_class_decl(allocator_t *allocator, parser_t *parser) {
  token_t *token = parser_peek_token(parser);
  if (!token_is(token, CLUX_TOKEN_KEYWORD, "class")) {
    return NULL;
  }
  location_t keyword_loc = *token_get_location(token);
  node_t *keyword = create_symbol_node(allocator);
  node_set_location(keyword, &keyword_loc);
  parser_next(parser); /* class */
  parser_skip_trivia(parser);

  node_t *node = create_class_decl_node(allocator);
  class_decl_node_set_keyword(node, keyword);
  node_set_location_span(node, &keyword_loc, &keyword_loc);
  const location_t *end_loc = &keyword_loc;

  /* 类名。 */
  node_t *name = parser_read_literal_identifier(allocator, parser);
  if (!name) {
    location_t loc = expression_error_location(parser, end_loc);
    parser_push_error(
        parser, create_error(allocator, &loc, "expected name after 'class'"));
    return node;
  }
  class_decl_node_set_name(node, name);
  end_loc = node_get_location(name);
  node_set_location_span(node, &keyword_loc, end_loc);
  parser_skip_trivia(parser);

  /* 泛型参数列表 [T, U]（可选）。 */
  token = parser_peek_token(parser);
  if (token_is(token, CLUX_TOKEN_SYMBOL, "[")) {
    node_t *generics = parser_read_func_decl_generics(allocator, parser);
    class_decl_node_set_generics(node, generics);
    end_loc = node_get_location(generics);
    node_set_location_span(node, &keyword_loc, end_loc);
    parser_skip_trivia(parser);
    token = parser_peek_token(parser);
  }

  /* 基类 extends Base（可选）。类型只取后缀层，避免把后续关键字或
     分隔符当作运算符吃掉（与 implements 宾语同一解析层）。 */
  if (token_is(token, CLUX_TOKEN_KEYWORD, "extends")) {
    parser_next(parser); /* extends */
    parser_skip_trivia(parser);
    node_t *base = parser_read_expr_postfix(allocator, parser);
    if (!base) {
      location_t loc = expression_error_location(parser, &keyword_loc);
      parser_push_error(
          parser,
          create_error(allocator, &loc, "expected type after 'extends'"));
      return node;
    }
    class_decl_node_set_extends(node, base);
    end_loc = node_get_location(base);
    node_set_location_span(node, &keyword_loc, end_loc);
    parser_skip_trivia(parser);
    token = parser_peek_token(parser);
  }

  /* implements 列表（可选）。 */
  if (token_is(token, CLUX_TOKEN_KEYWORD, "implements")) {
    node_t *implements = parser_read_implements(allocator, parser);
    class_decl_node_set_implements(node, implements);
    end_loc = node_get_location(implements);
    node_set_location_span(node, &keyword_loc, end_loc);
    parser_skip_trivia(parser);
    token = parser_peek_token(parser);
  }

  /* 无体 class（';' 直接收尾）= 类型前向声明（与 struct 同构）。
     声明只是占位协议，不携带继承信息：extends 只属于定义
     （2026-12-08 裁决——壳上 extends 是环/不完整类型的静默绕过）。 */
  if (token_is(token, CLUX_TOKEN_SYMBOL, ";")) {
    node_t *extends_base = class_decl_node_get_extends(node);
    if (extends_base) {
      parser_push_error(
          parser,
          create_error(allocator,
                       node_get_location(extends_base),
                       "extends clause is not allowed on a class declaration "
                       "without a body"));
      return node; /* 容错：返回不完整节点（槽保留），错误终止管线。 */
    }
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
        create_error(allocator, &loc, "expected '{' to start class body"));
    return node;
  }
  node_t *body = parser_read_class_members(allocator, parser);
  class_decl_node_set_body(node, body);
  node_set_location_span(node, &keyword_loc, node_get_location(body));
  return node;
}
