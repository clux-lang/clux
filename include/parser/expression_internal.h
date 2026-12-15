#ifndef _H_PARSER_EXPR_INTERNAL_
#define _H_PARSER_EXPR_INTERNAL_
#include "core/allocator.h"
#include "core/location.h"
#include "parser/lexer.h"
#include "parser/node.h"
#include "parser/parser.h"
#ifdef __cplusplus
extern "C" {
#endif

/* 表达式解析各文件共享的内部辅助。不对外暴露，仅供 src/parser 内部使用。 */

/* 用首尾子节点的位置拼出表达式自身的区间。 */
void node_set_location_span(node_t *node,
                            const location_t *begin,
                            const location_t *end);

/* 错误位置：优先指向当前未消费的 token；已到流末尾时退化为 fallback 的终点。 */
location_t expression_error_location(parser_t *parser,
                                     const location_t *fallback);

/* 取当前 token 之后第 offset 个 token（不移动游标）。 */
token_t *peek_token_at(parser_t *parser, size_t offset);

/* 编译器内建 #name(arg, ...)。 */
node_t *parser_read_expr_builtin(allocator_t *allocator, parser_t *parser);

/* 类型前缀层：指针、类型修饰、out、切片、数组、元组、optional。 */
node_t *parser_read_expr_type(allocator_t *allocator, parser_t *parser);

/* 类型表达式前缀链是否含 out（out 字段位/容器元素位门禁，
   delta-spec §5.17 规则 8）。 */
bool parser_type_chain_contains_out(node_t *expr);

/* 类型表达式根节点是否为直接 out 前缀（US202612150001 R4：
   形参位 `out T` 报错判定，`*out T` 根是指针前缀不误伤）。 */
bool parser_type_root_is_out(node_t *expr);

/* 函数类型 func |captures|(params) -> ret。 */
node_t *parser_read_expr_func_type(allocator_t *allocator, parser_t *parser);

/* 函数声明 / 定义 / 闭包。 */
node_t *parser_read_expr_func_decl(allocator_t *allocator, parser_t *parser);

/* 接口成员签名 func name(params): ret;，没有函数体。 */
node_t *parser_read_expr_func_signature(allocator_t *allocator,
                                        parser_t *parser);

/* 泛型参数列表 [T, U, ...]，函数声明与 union 定义共用。 */
node_t *parser_read_func_decl_generics(allocator_t *allocator,
                                       parser_t *parser);

/* 函数声明的形参列表 ( name: type, ... )，不含默认值。
   调用前当前 token 必须是 '('。 */
node_t *parser_read_func_decl_params(allocator_t *allocator, parser_t *parser);

/* 捕获列表 |x, y| 或 |(x: i32 = 1), (y: i32 = 2)|（白皮书 §3.3），
   函数声明/闭包与 defer 语句共用——defer 本质上是函数。
   调用前当前 token 必须是 '|'。 */
node_t *parser_read_func_decl_captures(allocator_t *allocator,
                                       parser_t *parser);

/* union 定义（tag union 与 cunion）。 */
node_t *parser_read_expr_union(allocator_t *allocator, parser_t *parser);

/* 单个字段 name: type;（struct / tag union / cunion 共用）。
   allow_decorators 为 true 时读取前导装饰器（struct 字段允许）。 */
node_t *parser_read_field(allocator_t *allocator,
                          parser_t *parser,
                          bool allow_decorators);

/* 枚举声明 enum Name: Underlying { Variant = value, ... }。 */
node_t *parser_read_expr_enum_decl(allocator_t *allocator, parser_t *parser);

/* 结构体声明 struct Name [generics]? [implements ...]? { members }。 */
node_t *parser_read_expr_struct_decl(allocator_t *allocator, parser_t *parser);

/* 类声明 class Name [generics]? [extends Type]? [implements ...]?
   { members }（delta-spec §5.16.1）。 */
node_t *parser_read_expr_class_decl(allocator_t *allocator, parser_t *parser);

/* implements 列表 implements I[S] & J[S]（struct 与 class 声明共用）。 */
node_t *parser_read_implements(allocator_t *allocator, parser_t *parser);

/* struct 成员列表入口（批 1 全形态收，方法门禁批 3 收紧）。 */
node_t *parser_read_struct_members(allocator_t *allocator, parser_t *parser);

/* class 成员列表入口（全成员形态 + pub 前缀 + CLASS_MEMBER 包装）。 */
node_t *parser_read_class_members(allocator_t *allocator, parser_t *parser);

/* 位域声明 bitfield Name: Underlying { field: width; ... }。 */
node_t *parser_read_expr_bitfield_decl(allocator_t *allocator,
                                       parser_t *parser);

/* 接口声明 interface Name[generics]? { func signature; ... }。 */
node_t *parser_read_expr_interface_decl(allocator_t *allocator,
                                        parser_t *parser);
#ifdef __cplusplus
}
#endif
#endif
