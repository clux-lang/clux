/* printer_expr.c——表达式渲染（拆分自 printer.c，US202612100001
   delta-design D5/D8）。优先级刻度（printer_internal.h 宏）、二元/
   一元运算符白名单表、pr_expr_min 最小加括号渲染。算法语义详述见
   原 printer.c 头注释（printer_internal.h 转录），本文件为表达式段
   搬移：未收录运算符显式报错（pr_fail_bad_expr），禁止静默兜底原文
   输出；调用点消解经 pr_lookup_loc 换模块前缀名，未命中原文放行
   （M2 cluxrt/跨模块消费收敛）。 */
#include "cbe/printer_internal.h"
#include "parser/node_assign.h"
#include "parser/node_binary.h"
#include "parser/node_builtin.h"
#include "parser/node_call.h"
#include "parser/node_construct.h"
#include "parser/node_construct_field.h"
#include "parser/node_group.h"
#include "parser/node_slice.h"
#include "parser/node_subscript.h"
#include "parser/node_ternary.h"
#include <string.h>

/* ---- 运算符白名单表 ---- */

/* 二元运算符白名单（clux 符号=C 符号；prec 越大结合越紧）。
   未收录符号返回 -1（显式报错，禁止兜底原文输出）。 */
static const struct {
  const char *clux;
  int prec;
} PR_BINOPS[] = {
    {"*", 80},
    {"/", 80},
    {"%", 80},
    {"+", 70},
    {"-", 70},
    {"<<", 60},
    {">>", 60},
    {"<", 50},
    {"<=", 50},
    {">", 50},
    {">=", 50},
    {"==", 45},
    {"!=", 45},
    {"&", 40},
    {"^", 35},
    {"|", 30},
    {"&&", 20},
    {"||", 10},
};

/* 一元前缀白名单（binary 半边形态：左子空）。 */
static const char *const PR_UNARY[] = {"-", "+", "!", "~", "*", "&"};

static bool pr_find_binop(node_t *symbol, int *prec_out) {
  for (size_t i = 0; i < sizeof(PR_BINOPS) / sizeof(PR_BINOPS[0]); i++) {
    if (pr_loc_is(symbol, PR_BINOPS[i].clux)) {
      *prec_out = PR_BINOPS[i].prec;
      return true;
    }
  }
  return false;
}

static bool pr_is_unary_op(node_t *symbol) {
  for (size_t i = 0; i < sizeof(PR_UNARY) / sizeof(PR_UNARY[0]); i++) {
    if (pr_loc_is(symbol, PR_UNARY[i])) {
      return true;
    }
  }
  return false;
}

/* ---- 优先级判定 ---- */

static int pr_expr_prec(node_t *node) {
  switch (node_get_kind(node)) {
  case CLUX_NODE_LITERAL_NUMERIC:
  case CLUX_NODE_LITERAL_STRING:
  case CLUX_NODE_LITERAL_BOOLEAN:
  case CLUX_NODE_LITERAL_IDENTIFIER:
  case CLUX_NODE_EXPR_GROUP:
  case CLUX_NODE_EXPR_CALL:
  case CLUX_NODE_EXPR_CONSTRUCT:
    return PR_PREC_ATOM;
  case CLUX_NODE_LITERAL_UNDEFINED:
    return PR_PREC_ATOM; /* undefined → C 零初始化器 {0}（M2-7b 批 13） */
  case CLUX_NODE_EXPR_SUBSCRIPT:
    return PR_PREC_SUBSCRIPT;
  case CLUX_NODE_EXPR_SLICE:
    return PR_PREC_ATOM; /* C 复合字面量是 primary（M2-7b 批 15） */
  case CLUX_NODE_EXPR_ASSIGN:
    return PR_PREC_ASSIGN;
  case CLUX_NODE_EXPR_BUILTIN: {
    /* is_none 判别式/sizeof/_Alignof 整体原子（M2-7b 批 16）；
       #some 零开销通道直渲值（批 18）由 pr_optional_construct 继承
       min 语境加括，复合字面量/NULL 亦原子。
       M2-7b 批 32：is_none $ptr 判别式整体= C 相等比较，按相等
       优先级（45）参与最小加括号——if 条件免三层括号
       （-Wparentheses-equality），一元操作数语境由调用方加括。 */
    node_t *bn_name = builtin_node_get_name(node);
    if (bn_name && pr_loc_is(bn_name, "is_none")) {
      node_t *channel = builtin_node_get_type(node);
      if (channel && pr_loc_is(channel, "$ptr")) {
        return 45;
      }
    }
    return PR_PREC_ATOM;
  }
  case CLUX_NODE_EXPR_TERNARY:
    return 5; /* C ?: 低于 ||（10）高于赋值（1）（M2-7b 批 14） */
  case CLUX_NODE_EXPR_PTR_MEMBER:
    /* 批 31：PTR_MEMBER 专用节点——指针接收者成员访问，后缀与下标
       同级（与 binary "." 一致）。 */
    return PR_PREC_SUBSCRIPT;
  case CLUX_NODE_EXPR_BINARY: {
    node_t *left = binary_node_get_left(node);
    node_t *right = binary_node_get_right(node);
    node_t *symbol = binary_node_get_symbol(node);
    if (!symbol) {
      return PR_PREC_UNKNOWN;
    }
    if (!left && right) {
      return PR_PREC_UNARY;
    }
    if (left && !right) {
      /* M2-7b 批 20：.&/.∗ 同形映射 C 一元前缀（&(x)/(*p)），按
         UNARY 优先级参与最小加括号；其余后缀形态维持 POSTFIX 拒绝位
         （pr_expr_min 入口 prec<0 走 pr_fail_bad_expr 收口）。 */
      if (pr_loc_is(symbol, ".&") || pr_loc_is(symbol, ".*")) {
        return PR_PREC_UNARY;
      }
      return PR_PREC_POSTFIX;
    }
    if (left && right && pr_loc_is(symbol, "as")) {
      return PR_PREC_AS;
    }
    if (left && right && pr_loc_is(symbol, ".")) {
      return PR_PREC_SUBSCRIPT; /* member 后缀与下标同级（M2-7b 批 12） */
    }
    int prec = PR_PREC_UNKNOWN;
    return pr_find_binop(symbol, &prec) ? prec : PR_PREC_UNKNOWN;
  }
  default:
    return PR_PREC_UNKNOWN;
  }
}

bool pr_expr_min(pr_t *pr, node_t *node, int min);

/* 未收录运算符/后缀形态报错（取符号原文入描述）。 */
static bool pr_fail_bad_expr(pr_t *pr, node_t *node) {
  int prec = pr_expr_prec(node);
  if (prec == PR_PREC_POSTFIX) {
    return cbe_fail_unsupported(pr->ctx, node, "postfix operator");
  }
  if (node_get_kind(node) == CLUX_NODE_EXPR_BINARY) {
    node_t *symbol = binary_node_get_symbol(node);
    const location_t *loc = symbol ? node_get_location(symbol) : NULL;
    if (loc_valid(loc)) {
      size_t len = (size_t)(loc->end.offset - loc->begin.offset);
      if (len > 0 && len < 24) {
        char desc[40]; /* "operator '" 10 字节 + 符号 <24 字节 + 引号+NUL */
        memcpy(desc, "operator '", 10);
        size_t used = 10;
        memcpy(desc + used, loc->begin.offset, len);
        used += len;
        memcpy(desc + used, "'", 2);
        return cbe_fail_unsupported(pr->ctx, node, desc);
      }
    }
  }
  return cbe_fail_unsupported(pr->ctx, node, cbe_kind_desc(node));
}

/* ---- 最小加括号渲染 ---- */

bool pr_expr_min(pr_t *pr, node_t *node, int min) {
  int prec = pr_expr_prec(node);
  if (prec < 0) {
    return pr_fail_bad_expr(pr, node);
  }
  bool parens = prec < min;
  if (parens) {
    string_push(pr->out, '(');
  }
  switch (node_get_kind(node)) {
  case CLUX_NODE_LITERAL_NUMERIC:
    if (!pr_append_numeric(pr, node)) {
      return false;
    }
    break;
  case CLUX_NODE_LITERAL_STRING:
  case CLUX_NODE_LITERAL_BOOLEAN:
    if (!pr_append_loc(pr, node)) {
      return false;
    }
    break;
  case CLUX_NODE_LITERAL_UNDEFINED:
    /* undefined 字面量 → C 零初始化器 {0}（N5 生命周期合成的
       var <tmp>: T = undefined 中转 var；标量/聚合 C11 均合法）。 */
    if (!pr_out_str(pr, "{0}")) {
      return false;
    }
    break;
  case CLUX_NODE_LITERAL_IDENTIFIER: {
    /* 批 26 机械渲染 R2/R4：标识符渲名统一走 pr_append_ident——
       R4 局部名集合命中渲原文（局部 var/形参与模块级符号无前缀
       关系），未命中走消解表：值位置优先挂载 var 符号
       （c_symbol_var），再函数符号（c_symbol），miss 渲原文
       （外模块/内建）。 */
    if (!pr_append_ident(pr, node)) {
      return false;
    }
    break;
  }
  case CLUX_NODE_EXPR_GROUP: {
    string_push(pr->out, '(');
    node_t *inner = group_node_get_expr(node);
    if (!inner) {
      return cbe_fail_unsupported(pr->ctx, node, cbe_kind_desc(node));
    }
    if (!pr_expr_min(pr, inner, 0)) {
      return false; /* 内层已报错 */
    }
    string_push(pr->out, ')');
    break;
  }
  case CLUX_NODE_EXPR_SUBSCRIPT: {
    /* M2-7b 批 22：下标按 TYPE 槽判别通道分化。clux 数组是值类型
       （传递即 copy），C 表示为 struct 包裹（typedef struct { <elem>
       data[N]; } <mangle>;），$arr 通道渲 base.data[index]（保后缀
       结合，min=SUBSCRIPT+1）；$slice 通道渲
       (base).ptr[cluxrt_check_index((base).len, (size_t)(index))]——
       base 双次渲染沿 #take 逗号表达式先例，越界走 cluxrt 确定性
       报错（与 VM 语义一致）。TYPE 槽为 mount 回填的合成叶（$
       前缀用户不可达，只作判据永不渲出）；缺槽（真实管线必经
       mount 回填，缺槽即异常 AST）/argc≠1/未知通道显式拒绝，
       与 transform 同判据——双层跳过原则。 */
    node_t *channel = subscript_node_get_type(node);
    node_t *base = subscript_node_get_base(node);
    if (!base) {
      return cbe_fail_unsupported(pr->ctx, node, "subscript without base");
    }
    if (!channel) {
      return cbe_fail_unsupported(
          pr->ctx, node, "subscript without a discriminator channel");
    }
    if (subscript_node_get_arg_count(node) != 1) {
      return cbe_fail_unsupported(
          pr->ctx, node, "subscript expects one index argument");
    }
    node_t *idx = subscript_node_get_arg(node, 0);
    if (!idx) {
      return cbe_fail_unsupported(pr->ctx, node, "subscript without an index");
    }
    if (pr_loc_is(channel, "$arr")) {
      if (!pr_expr_min(pr, base, PR_PREC_SUBSCRIPT + 1) ||
          !pr_out_str(pr, ".data[") ||
          !pr_expr_min(pr, idx, PR_PREC_ASSIGN + 1) || !pr_out_str(pr, "]")) {
        return false;
      }
    } else if (pr_loc_is(channel, "$slice")) {
      if (!pr_out_str(pr, "(") || !pr_expr_min(pr, base, 0) ||
          !pr_out_str(pr, ").ptr[cluxrt_check_index((") ||
          !pr_expr_min(pr, base, 0) || !pr_out_str(pr, ").len, (size_t)(") ||
          !pr_expr_min(pr, idx, 0) || !pr_out_str(pr, "))]")) {
        return false;
      }
    } else {
      return cbe_fail_unsupported(pr->ctx, node, "unknown subscript channel");
    }
    break;
  }
  case CLUX_NODE_EXPR_CONSTRUCT: {
    /* M2-7b 批 9：构造初始化器 → C 聚合字面量 { ... }（初始化器语境；
       TYPE 槽由 var 声明承担，不重复渲）。具名字段渲 C11 具名初始化器
       .name = value，位置元素直渲。零元素构造渲 {0}（#520：空构造
       .Flags{} 全零——C 聚合首成员零初始化即全零；`{}` 是 GNU 扩展
       非标准 C11）。 */
    size_t count = construct_node_get_elem_count(node);
    if (count == 0) {
      return pr_out_str(pr, "{0}");
    }
    string_push(pr->out, '{');
    for (size_t i = 0; i < count; i++) {
      if (i > 0) {
        string_append_cstr(pr->out, ", ");
      }
      node_t *elem = construct_node_get_elem(node, i);
      if (!elem) {
        return cbe_fail_unsupported(pr->ctx, node, "null construct element");
      }
      if (node_get_kind(elem) == CLUX_NODE_EXPR_CONSTRUCT_FIELD) {
        node_t *fname = construct_field_node_get_name(elem);
        node_t *fvalue = construct_field_node_get_value(elem);
        if (!fname || !fvalue) {
          return cbe_fail_unsupported(
              pr->ctx, elem, "unnamed or valueless construct field");
        }
        string_push(pr->out, '.');
        if (!pr_append_loc(pr, fname)) {
          return false;
        }
        /* 批 26 机械渲染 R3：.$callee 字段值无条件渲函数符号——
           优先级高于 R4（局部挂载 {.$callee = $defer$4} 中字段值是
           提升函数名，须渲消解符号；接收者才是局部 var 走 R4 原文）。
           未命中渲原文（前向引用异常兜底）。其余字段值走通用渲染。 */
        if (pr_loc_is(fname, "$callee") &&
            node_get_kind(fvalue) == CLUX_NODE_LITERAL_IDENTIFIER) {
          cbe_name_entry_t *entry = pr_lookup_loc(pr->ctx, fvalue);
          if (!pr_out_str(pr, " = ") ||
              !(entry ? pr_out_str(pr, string_get_data(entry->c_symbol))
                      : pr_append_loc(pr, fvalue))) {
            return false;
          }
        } else if (!pr_out_str(pr, " = ") ||
                   !pr_expr_min(pr, fvalue, PR_PREC_ASSIGN + 1)) {
          return false;
        }
      } else if (!pr_expr_min(pr, elem, PR_PREC_ASSIGN + 1)) {
        return false;
      }
    }
    string_push(pr->out, '}');
    break;
  }
  case CLUX_NODE_EXPR_SLICE: {
    /* M2-7b 批 15：切片表达式 → C 复合字面量
       (clux_slice_<elem>){ base + lo, (size_t)(hi - lo) }。TYPE 槽为
       mount 回填的元素类型 leaf（T7b 显式化协议），经 pr_slice_type 注
       册/去重 typedef 名；四槽全非 NULL 才渲染（缺省边界/未回填元素
       类型显式拒绝，与 transform 同判据——双层跳过原则）。 */
    node_t *base = slice_node_get_base(node);
    node_t *lo = slice_node_get_lo(node);
    node_t *hi = slice_node_get_hi(node);
    node_t *type = slice_node_get_type(node);
    node_t *channel = slice_node_get_channel(node);
    if (!base || !lo || !hi || !type) {
      return cbe_fail_unsupported(
          pr->ctx, node, "slice without explicit bounds or element type");
    }
    if (!pr_out_str(pr, "(") || !pr_slice_type(pr, type) ||
        !pr_out_str(pr, "){ ")) {
      return false;
    }
    /* M2-7b 批 29：base 判别通道分化（mount 回填，镜像下标批 22）——
       $slice 渲 (base).ptr + lo（base 为 clux_slice 结构值，指针须取
       .ptr 字段）；$arr 渲 (base).data + lo（clux_arr 包裹结构取 .data
       数组成员后衰减）；通道缺省为指针/str 基，原生指针算术 base + lo
       保持原渲染。其余（含类型位置的实例化糖）不强填，cbe 按缺槽走
       原生通道，未知通道显式拒绝。 */
    if (channel && pr_loc_is(channel, "$slice")) {
      if (!pr_out_str(pr, "(") || !pr_expr_min(pr, base, 0) ||
          !pr_out_str(pr, ").ptr + ") || !pr_expr_min(pr, lo, PR_PREC_UNARY)) {
        return false;
      }
    } else if (channel && pr_loc_is(channel, "$arr")) {
      if (!pr_out_str(pr, "(") || !pr_expr_min(pr, base, 0) ||
          !pr_out_str(pr, ").data + ") || !pr_expr_min(pr, lo, PR_PREC_UNARY)) {
        return false;
      }
    } else if (channel) {
      return cbe_fail_unsupported(pr->ctx, node, "unknown slice base channel");
    } else if (!pr_expr_min(pr, base, PR_PREC_UNARY) ||
               !pr_out_str(pr, " + ") || !pr_expr_min(pr, lo, PR_PREC_UNARY)) {
      return false;
    }
    if (!pr_out_str(pr, ", (size_t)(") || !pr_expr_min(pr, hi, 0) ||
        !pr_out_str(pr, " - ") || !pr_expr_min(pr, lo, 0) ||
        !pr_out_str(pr, ") }")) {
      return false;
    }
    break;
  }
  case CLUX_NODE_EXPR_TERNARY: {
    /* M2-7b 批 14：三元 cond ? a : b 与 C 同形（右结合）。cond 为
       C conditional-expression 位任意式免括；then/else 同级嵌套
       三元均合法免括。 */
    node_t *cond = ternary_node_get_condition(node);
    node_t *then = ternary_node_get_then(node);
    node_t *els = ternary_node_get_else(node);
    if (!cond || !then || !els) {
      return cbe_fail_unsupported(pr->ctx, node, cbe_kind_desc(node));
    }
    if (!pr_expr_min(pr, cond, 0) || !pr_out_str(pr, " ? ") ||
        !pr_expr_min(pr, then, 5) || !pr_out_str(pr, " : ") ||
        !pr_expr_min(pr, els, 5)) {
      return false;
    }
    break;
  }
  case CLUX_NODE_EXPR_ASSIGN: {
    node_t *left = assign_node_get_left(node);
    node_t *value = assign_node_get_value(node);
    if (!left || !value) {
      return cbe_fail_unsupported(pr->ctx, node, cbe_kind_desc(node));
    }
    /* 仅 "="（复合赋值 M2）；右结合：右侧同为赋值不加括号。 */
    if (!pr_expr_min(pr, left, PR_PREC_ASSIGN + 1) || !pr_out_str(pr, " = ") ||
        !pr_expr_min(pr, value, PR_PREC_ASSIGN)) {
      return false;
    }
    break;
  }
  case CLUX_NODE_EXPR_CALL: {
    node_t *callee = call_node_get_callee(node);
    if (!callee) {
      return cbe_fail_unsupported(pr->ctx, node, cbe_kind_desc(node));
    }
    /* T2.2b env 首参 ABI：clux 函数调用点注入 clux_env 首实参（全函数
       C 签名首参统一 cluxrt_env_t *clux_env，pr_signature 对位）。
       注入判别镜像定义侧：callee 标识符命中消解表=clux 函数（注入）；
       miss 但带 <module_hash>_ 前缀=跨模块 clux 函数（名字注册在定义
       方模块表，消费方 emit 期 miss；注入）；裸名 miss（FFI cfunc/
       cluxrt 内建——不进消解表）豁免不注入；非标识符 callee
       （$callee invoke 链/methodcall 等）恒注入（闭包 C 签名
       env 前 captured $env 后，调用点实参序 clux_env, $env, ... 对位）。
       void_env 判定（pr_body_uses_env）镜像本判据——改此处须同步。 */
    bool inject_env = true;
    if (node_get_kind(callee) == CLUX_NODE_LITERAL_IDENTIFIER) {
      /* 调用点消解：callee 位置语义是函数，渲函数符号；未命中原文
         放行（M2 cluxrt/跨模块消费收敛）。 */
      cbe_name_entry_t *entry = pr_lookup_loc(pr->ctx, callee);
      if (entry) {
        pr_out_str(pr, string_get_data(entry->c_symbol));
      } else {
        if (!pr_append_loc(pr, callee)) {
          return false;
        }
        inject_env = pr_loc_is_module_prefixed(callee);
      }
    } else if (!pr_expr_min(pr, callee, 0)) {
      /* 批 26 机械渲染：binary callee（X.$callee 协议形态）走通用
         member 渲染（min=0，postfix 形态免括），实参全量渲
         （含 $env 首参，与带 $env 形参的 C 签名字面匹配）。 */
      return false;
    }
    string_push(pr->out, '(');
    if (inject_env) {
      pr_out_str(pr, "clux_env");
    }
    size_t argc = call_node_get_arg_count(node);
    for (size_t i = 0; i < argc; i++) {
      if (inject_env || i > 0) {
        string_append_cstr(pr->out, ", ");
      }
      if (!pr_expr_min(pr, call_node_get_arg(node, i), PR_PREC_ASSIGN + 1)) {
        return false;
      }
    }
    string_push(pr->out, ')');
    break;
  }
  case CLUX_NODE_EXPR_BINARY: {
    node_t *left = binary_node_get_left(node);
    node_t *right = binary_node_get_right(node);
    node_t *symbol = binary_node_get_symbol(node);
    if (!left && right) {
      /* 一元前缀：白名单符号贴操作数；min=UNARY+1 强制括住嵌套一元
         （防 "--"/"&&" 黏连成 C 的其他运算符）。 */
      if (!pr_is_unary_op(symbol) || !pr_append_loc(pr, symbol) ||
          !pr_expr_min(pr, right, PR_PREC_UNARY + 1)) {
        return pr_fail_bad_expr(pr, node);
      }
      break;
    }
    if (left && right && pr_loc_is(symbol, "as")) {
      /* binary-as 转型：(T)(expr)。 */
      string_push(pr->out, '(');
      if (!pr_type(pr, right)) {
        return false;
      }
      string_append_cstr(pr->out, ")(");
      if (!pr_expr_min(pr, left, PR_PREC_AS)) {
        return false;
      }
      string_push(pr->out, ')');
      break;
    }
    if (left && right && pr_loc_is(symbol, ".")) {
      /* member 访问（M2-7b 批 12）：left.right 与 C 同形。接收者保住
         postfix 结合（min 取 SUBSCRIPT+1）；字段名须为标识符原文。
         M2-7b 批 31：指针接收者已由 sema mount 替换为 PTR_MEMBER
         专用节点，此处恒渲 `.`（struct 值接收者），$ptr TYPE 槽
         判别协议退役。 */
      if (node_get_kind(right) != CLUX_NODE_LITERAL_IDENTIFIER ||
          !pr_expr_min(pr, left, PR_PREC_SUBSCRIPT + 1) ||
          !pr_out_str(pr, ".") || !pr_append_loc(pr, right)) {
        return pr_fail_bad_expr(pr, node);
      }
      break;
    }
    if (left && !right) {
      /* M2-7b 批 20：后缀一元 .&/.∗：取址/解引用直接同形映射 C。恒括
         号包操作数——`.&` 的 & 与 `.*` 的 * 都是 C 一元前缀，括号隔断
         与外层/内层运算符的黏连（含 "--"/"&&" 类 C 拼接运算符风险）。
         `.!` 已由 mount 改写为 #take 内建（批 20），到达此处即判别通道
         未回填（非 optional/无类型），pr_fail_bad_expr 显式拒绝。 */
      if (pr_loc_is(symbol, ".&")) {
        if (!pr_out_str(pr, "&(") || !pr_expr_min(pr, left, 0) ||
            !pr_out_str(pr, ")")) {
          return false;
        }
        break;
      }
      if (pr_loc_is(symbol, ".*")) {
        if (!pr_out_str(pr, "(*") || !pr_expr_min(pr, left, 0) ||
            !pr_out_str(pr, ")")) {
          return false;
        }
        break;
      }
      return pr_fail_bad_expr(pr, node);
    }
    if (left && right && (pr_loc_is(symbol, "==") || pr_loc_is(symbol, "!="))) {
      /* M2-7b 批 22：str 内容相等——TYPE 槽为 mount 回填的 $str 判别叶
         时分派 cluxrt_str_eq（strcmp 判等语义；str 的 C 表示是
         const char*，指针判等不等价），!= 加 ! 前缀。call 后缀形态最高
         结合，实参免括（min=0 与 #len $str 通道同款）；缺槽保持原生
         binop 渲染（序数比较不受影响），未知通道显式拒绝。 */
      node_t *channel = binary_node_get_type(node);
      if (channel) {
        if (!pr_loc_is(channel, "$str")) {
          return cbe_fail_unsupported(pr->ctx, node, "unknown eq channel");
        }
        if (pr_loc_is(symbol, "!=") && !pr_out_str(pr, "!")) {
          return false;
        }
        if (!pr_out_str(pr, "cluxrt_str_eq(") || !pr_expr_min(pr, left, 0) ||
            !pr_out_str(pr, ", ") || !pr_expr_min(pr, right, 0) ||
            !pr_out_str(pr, ")")) {
          return false;
        }
        break;
      }
    }
    int op_prec = PR_PREC_UNKNOWN;
    if (!left || !right || !pr_find_binop(symbol, &op_prec)) {
      return pr_fail_bad_expr(pr, node);
    }
    /* 左结合：左子 op_prec、右子 op_prec+1（a-(b-c) 保括号，
       (a-b)-c 不加）。运算符两侧各一空格。 */
    if (!pr_expr_min(pr, left, op_prec) || !string_push(pr->out, ' ') ||
        !pr_append_loc(pr, symbol) || !string_push(pr->out, ' ') ||
        !pr_expr_min(pr, right, op_prec + 1)) {
      return false;
    }
    break;
  }
  case CLUX_NODE_EXPR_PTR_MEMBER: {
    /* M2-7b 批 31：指针接收者成员访问——sema mount 在指针接收者判定点
       从 binary "." 节点替换产出，渲 left->right 与 C -> 同构。接收者
       保住 postfix 结合（min 取 SUBSCRIPT+1）；字段名须为标识符
       原文。 */
    node_t *left = binary_node_get_left(node);
    node_t *right = binary_node_get_right(node);
    if (node_get_kind(right) != CLUX_NODE_LITERAL_IDENTIFIER ||
        !pr_expr_min(pr, left, PR_PREC_SUBSCRIPT + 1) ||
        !pr_out_str(pr, "->") || !pr_append_loc(pr, right)) {
      return pr_fail_bad_expr(pr, node);
    }
    break;
  }
  case CLUX_NODE_EXPR_BUILTIN: {
    /* M2-7b 批 16：内建第一片。#is_none 按 TYPE 槽判别通道分化
       （$ptr=尾星零开销表示 → 指针比 NULL；$opt → 判 has 位）；
       #sizeof/#alignof 实参是类型表达式，渲 sizeof(T)/_Alignof(T)
       （binary-as 右子同通道 pr_type）。其余内建显式拒绝（后续批次），
       与 transform 同判据——双层跳过原则。
       M2-7b 批 18：#some(T,v)/#none(T) optional 构造对——arg0 类型
       表达式经 pr_optional_construct 分通道渲染（零开销直渲值/NULL，
       非零开销 C11 复合字面量）。min 下界透传：零开销 some 直渲值
       须继承结合性语境（parens 包装外层免双重加括）。
       M2-7b 批 19：#len(v) 按 TYPE 槽判别通道分化——$slice 渲
       (v).len（恒括号，字段名与 slice 胖指针 typedef 对齐）；$str 渲
       cluxrt_str_len(v)（走 cluxrt 通道，不改产物 include 面）；其余
       文本=class __len__ 方法全局 id，渲 id(v)（实参 min=ASSIGN+1 与
       call 同款；经消解表换模块前缀名，未命中原文放行）。 */
    node_t *name = builtin_node_get_name(node);
    if (!name) {
      return cbe_fail_unsupported(pr->ctx, node, cbe_kind_desc(node));
    }
    if (pr_loc_is(name, "is_none")) {
      node_t *channel = builtin_node_get_type(node);
      if (!channel) {
        return cbe_fail_unsupported(
            pr->ctx, node, "is_none without a discriminator channel");
      }
      if (builtin_node_get_arg_count(node) != 1) {
        return cbe_fail_unsupported(
            pr->ctx, node, "is_none expects one argument");
      }
      const char *open;
      const char *close;
      if (pr_loc_is(channel, "$ptr")) {
        /* 批 32：外层括号交由 pr_expr_min 按相等优先级补——原子语境
           不再加括（if 条件免 -Wparentheses-equality）。 */
        open = "(";
        close = ") == NULL";
      } else if (pr_loc_is(channel, "$opt")) {
        open = "(!(";
        close = ").has)";
      } else {
        return cbe_fail_unsupported(pr->ctx, node, "unknown is_none channel");
      }
      if (!pr_out_str(pr, open) ||
          !pr_expr_min(pr, builtin_node_get_arg(node, 0), 0) ||
          !pr_out_str(pr, close)) {
        return false;
      }
      break;
    }
    if (pr_loc_is(name, "take")) {
      /* M2-7b 批 20：#take 断言取载荷（`.!` 后缀糖的 mount 改写形态，
         exec 同走 clux_context_take）。$ptr 通道（?*T/?str 尾星零开销）
         判 x != NULL；$opt 通道判 (x).has 取 (x).val。检查用逗号表达式
         承载——保证表达式语境（return/实参/初始化器）合法，none 即经
         cluxrt_check_opt panic（与 VM `.!` none 报错语义一致）。 */
      node_t *channel = builtin_node_get_type(node);
      if (!channel) {
        return cbe_fail_unsupported(
            pr->ctx, node, "take without a discriminator channel");
      }
      if (builtin_node_get_arg_count(node) != 1) {
        return cbe_fail_unsupported(pr->ctx, node, "take expects one argument");
      }
      node_t *arg = builtin_node_get_arg(node, 0);
      if (!arg) {
        return cbe_fail_unsupported(pr->ctx, node, "take without an argument");
      }
      if (pr_loc_is(channel, "$ptr")) {
        if (!pr_out_str(pr, "(cluxrt_check_opt((") ||
            !pr_expr_min(pr, arg, 0) ||
            !pr_out_str(pr, ") != NULL, \"optional take on none\"), (") ||
            !pr_expr_min(pr, arg, 0) || !pr_out_str(pr, "))")) {
          return false;
        }
      } else if (pr_loc_is(channel, "$opt")) {
        if (!pr_out_str(pr, "(cluxrt_check_opt((") ||
            !pr_expr_min(pr, arg, 0) ||
            !pr_out_str(pr, ").has, \"optional take on none\"), (") ||
            !pr_expr_min(pr, arg, 0) || !pr_out_str(pr, ").val)")) {
          return false;
        }
      } else {
        return cbe_fail_unsupported(pr->ctx, node, "unknown take channel");
      }
      break;
    }
    if (pr_loc_is(name, "len")) {
      node_t *channel = builtin_node_get_type(node);
      if (!channel) {
        return cbe_fail_unsupported(
            pr->ctx, node, "len without a discriminator channel");
      }
      if (builtin_node_get_arg_count(node) != 1) {
        return cbe_fail_unsupported(pr->ctx, node, "len expects one argument");
      }
      node_t *arg = builtin_node_get_arg(node, 0);
      if (!arg) {
        return cbe_fail_unsupported(pr->ctx, node, "len without an argument");
      }
      if (pr_loc_is(channel, "$slice")) {
        if (!pr_out_str(pr, "(") || !pr_expr_min(pr, arg, 0) ||
            !pr_out_str(pr, ").len")) {
          return false;
        }
      } else if (pr_loc_is(channel, "$str")) {
        if (!pr_out_str(pr, "cluxrt_str_len(") || !pr_expr_min(pr, arg, 0) ||
            !pr_out_str(pr, ")")) {
          return false;
        }
      } else {
        /* T2.2b：class __len__ 方法是 clux 函数（C 签名 env 首参），
           命中消解表或带 <module_hash>_ 前缀（跨模块）时注入
           clux_env 首实参；裸名 miss 原文放行不注入
           （与 EXPR_CALL 调用点注入判别同款，void_env 扫描已镜像）。 */
        cbe_name_entry_t *entry = pr_lookup_loc(pr->ctx, channel);
        bool prefixed = pr_loc_is_module_prefixed(channel);
        if (entry || prefixed) {
          if (entry && !pr_out_str(pr, string_get_data(entry->c_symbol))) {
            return false;
          }
          if (!entry && !pr_append_loc(pr, channel)) {
            return false;
          }
          if (!pr_out_str(pr, "(clux_env, ") ||
              !pr_expr_min(pr, arg, PR_PREC_ASSIGN + 1) ||
              !pr_out_str(pr, ")")) {
            return false;
          }
        } else if (!pr_append_loc(pr, channel) || !pr_out_str(pr, "(") ||
                   !pr_expr_min(pr, arg, PR_PREC_ASSIGN + 1) ||
                   !pr_out_str(pr, ")")) {
          return false;
        }
      }
      break;
    }
    if (pr_loc_is(name, "sizeof") || pr_loc_is(name, "alignof")) {
      if (builtin_node_get_arg_count(node) != 1) {
        return cbe_fail_unsupported(
            pr->ctx, node, "sizeof/alignof expects one type");
      }
      if (!pr_out_str(pr,
                      pr_loc_is(name, "alignof") ? "_Alignof(" : "sizeof(") ||
          !pr_type(pr, builtin_node_get_arg(node, 0)) || !pr_out_str(pr, ")")) {
        return false;
      }
      break;
    }
    if (pr_loc_is(name, "some")) {
      if (builtin_node_get_arg_count(node) != 2) {
        return cbe_fail_unsupported(
            pr->ctx, node, "some expects a type and a value");
      }
      node_t *base = builtin_node_get_arg(node, 0);
      node_t *value = builtin_node_get_arg(node, 1);
      if (!base || !value) {
        return cbe_fail_unsupported(
            pr->ctx, node, "some without a base type or value");
      }
      if (!pr_optional_construct(pr, base, value, min)) {
        return false;
      }
      break;
    }
    if (pr_loc_is(name, "none")) {
      if (builtin_node_get_arg_count(node) != 1) {
        return cbe_fail_unsupported(pr->ctx, node, "none expects one type");
      }
      node_t *base = builtin_node_get_arg(node, 0);
      if (!base) {
        return cbe_fail_unsupported(pr->ctx, node, "none without a base type");
      }
      if (!pr_optional_construct(pr, base, NULL, min)) {
        return false;
      }
      break;
    }
    return cbe_fail_unsupported(pr->ctx, node, cbe_kind_desc(node));
  }
  default:
    return pr_fail_bad_expr(pr, node);
  }
  if (parens) {
    string_push(pr->out, ')');
  }
  return true;
}
