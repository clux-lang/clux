#include "sema/verify.h"
#include <string.h>
#include "parser/node.h"
#include "parser/node_construct.h"
#include "parser/node_stmt_var.h"
#include "parser/node_stmt_type.h"
#include "parser/node_stmt_func.h"
#include "parser/node_func_decl.h"
#include "parser/node_func_capture.h"
#include "parser/node_stmt_struct.h"
#include "parser/node_struct_decl.h"
#include "parser/node_stmt_union.h"
#include "parser/node_union.h"
#include "parser/node_stmt_interface.h"
#include "parser/node_interface_decl.h"
#include "parser/node_builtin.h"
#include "parser/node_stmt_expr.h"
#include "parser/node_call.h"
#include "parser/node_binary.h"

/* 通用根形态：pass 边界树非空且根保持 PROGRAM（语义期/desugar..hoist/检查期
   全体 pass 的公共契约；输出期行作用于 pipeline_output 前的 final
   树）。 */
static int verify_root_form(node_t *tree) {
  if (!tree) {
    return PASS_VERIFY_NULL_TREE;
  }
  if (node_get_kind(tree) != CLUX_NODE_PROGRAM) {
    return PASS_VERIFY_BAD_ROOT;
  }
  return PASS_VERIFY_OK;
}

/* 语义期出口细则（T2+T3）：全树无 comptime 构造残留——语义期 已把
   comptime var 语句定义摘除、引用点折叠为字面量（T2），comptime if
   剪枝、comptime foreach 展开、var 装饰器消费（T3）。边界上任意
   STMT_VAR 的 COMPTIME 槽非 NULL / COMPTIME_IF / COMPTIME_FOREACH
   节点均为契约违约。 */
static int scan_comptime_residue(node_t *node) {
  if (!node) {
    return 0;
  }
  node_kind_t kind = node_get_kind(node);
  if (kind == CLUX_NODE_STMT_COMPTIME_IF ||
      kind == CLUX_NODE_STMT_COMPTIME_FOREACH) {
    return 1;
  }
  if (kind == CLUX_NODE_STMT_VAR && stmt_var_node_get_comptime(node)) {
    return 1;
  }
  size_t count = vec_get_size(node_get_children(node));
  for (size_t idx = 0; idx < count; idx++) {
    if (scan_comptime_residue(node_get_child(node, idx))) {
      return 1;
    }
  }
  return 0;
}

/* ---- 泛型物化出口（T4）：无分配器环境的零分配谓词 ----
   location 即源码序区间（offset 指针 + 长度），文本比较走区间
   memcmp（长度相等 + 内容相等），全程零分配。 */

/* 两 location 区间文本相等判定（长短不等/内容不等均假）。 */
static int verify_loc_eq(const location_t *a, const location_t *b) {
  if (!a || !b || !a->begin.offset || !b->begin.offset || !a->end.offset ||
      !b->end.offset) {
    return 0;
  }
  size_t len_a = (size_t)(a->end.offset - a->begin.offset);
  size_t len_b = (size_t)(b->end.offset - b->begin.offset);
  if (len_a != len_b) {
    return 0;
  }
  return memcmp(a->begin.offset, b->begin.offset, len_a) == 0;
}

/* 名字形态：无孩子 SYMBOL / LITERAL_IDENTIFIER 叶。 */
static int verify_is_name_form(node_t *node) {
  return node && vec_get_size(node_get_children(node)) == 0 &&
         (node_get_kind(node) == CLUX_NODE_SYMBOL ||
          node_get_kind(node) == CLUX_NODE_LITERAL_IDENTIFIER);
}

/* 语句 → 泛型参数表节点（TYPE/FUNC/STRUCT/UNION/INTERFACE 五 kind）。 */
static node_t *verify_stmt_generics_node(node_t *stmt) {
  switch (node_get_kind(stmt)) {
  case CLUX_NODE_STMT_TYPE:
    return stmt_type_node_get_generics(stmt);
  case CLUX_NODE_STMT_FUNC: {
    node_t *decl = stmt_func_node_get_func_decl(stmt);
    return decl ? func_decl_node_get_generics(decl) : NULL;
  }
  case CLUX_NODE_STMT_STRUCT: {
    node_t *decl = stmt_struct_node_get_struct_decl(stmt);
    return decl ? struct_decl_node_get_generics(decl) : NULL;
  }
  case CLUX_NODE_STMT_UNION: {
    node_t *decl = stmt_union_node_get_union_decl(stmt);
    return decl ? union_node_get_generics(decl) : NULL;
  }
  case CLUX_NODE_STMT_INTERFACE: {
    node_t *decl = stmt_interface_node_get_interface_decl(stmt);
    return decl ? interface_decl_node_get_generics(decl) : NULL;
  }
  default:
    return NULL;
  }
}

/* 语句 → 声明名节点（同上五 kind）。 */
static node_t *verify_stmt_name_node(node_t *stmt) {
  switch (node_get_kind(stmt)) {
  case CLUX_NODE_STMT_TYPE:
    return stmt_type_node_get_name(stmt);
  case CLUX_NODE_STMT_FUNC: {
    node_t *decl = stmt_func_node_get_func_decl(stmt);
    return decl ? func_decl_node_get_name(decl) : NULL;
  }
  case CLUX_NODE_STMT_STRUCT: {
    node_t *decl = stmt_struct_node_get_struct_decl(stmt);
    return decl ? struct_decl_node_get_name(decl) : NULL;
  }
  case CLUX_NODE_STMT_UNION: {
    node_t *decl = stmt_union_node_get_union_decl(stmt);
    return decl ? union_node_get_name(decl) : NULL;
  }
  case CLUX_NODE_STMT_INTERFACE: {
    node_t *decl = stmt_interface_node_get_interface_decl(stmt);
    return decl ? interface_decl_node_get_name(decl) : NULL;
  }
  default:
    return NULL;
  }
}

/* 带非空泛型参数表的声明语句 = 泛型定义。 */
static int verify_stmt_is_generic_def(node_t *stmt) {
  node_t *generics = verify_stmt_generics_node(stmt);
  return generics && vec_get_size(node_get_children(generics)) > 0;
}

/* 未物化泛型使用点扫描：SUBSCRIPT base 命中残留泛型定义名（loc 区间
   文本相等）且全实参名字形态 = 违约（名字形态实参本应已被折为实例名
   叶）；复合实参（W[*i32]）不违约——运行期实例化兜底通道；扫描跳过
   残留泛型定义语句本身（体内自引用合法，物化器已按实例代换）。 */
static int scan_unmaterialized(node_t *node,
                               const location_t **def_locs,
                               size_t def_count) {
  if (!node) {
    return 0;
  }
  if (node_get_kind(node) == CLUX_NODE_EXPR_SUBSCRIPT) {
    vec_t *children = node_get_children(node);
    node_t *base =
        vec_get_size(children) > 0 ? (node_t *)vec_get(children, 0) : NULL;
    int all_names = verify_is_name_form(base);
    for (size_t idx = 1; all_names && idx < vec_get_size(children); idx++) {
      if (!verify_is_name_form((node_t *)vec_get(children, idx))) {
        all_names = 0;
      }
    }
    if (all_names && base) {
      const location_t *base_loc = node_get_location(base);
      for (size_t d = 0; d < def_count; d++) {
        if (verify_loc_eq(base_loc, def_locs[d])) {
          return 1;
        }
      }
    }
  }
  size_t count = vec_get_size(node_get_children(node));
  for (size_t idx = 0; idx < count; idx++) {
    if (scan_unmaterialized(node_get_child(node, idx), def_locs, def_count)) {
      return 1;
    }
  }
  return 0;
}

/* 泛型残留出口细则（T4）：收集顶层残留泛型定义名 loc（被消费定义已
   摘除，残留即无名字形态使用点的模板），全树扫描未物化使用点。
   def_locs 上限 64——超限直接放行（防数组漏写，物化实例数另有
   GENERIC_MAX_INSTANCES 上限兜底）。 */
static int scan_generic_residue(node_t *tree) {
  const location_t *def_locs[64];
  size_t def_count = 0;
  vec_t *prog = node_get_children(tree);
  for (size_t idx = 0; idx < vec_get_size(prog); idx++) {
    node_t *stmt = (node_t *)vec_get(prog, idx);
    if (!stmt || !verify_stmt_is_generic_def(stmt)) {
      continue;
    }
    node_t *name = verify_stmt_name_node(stmt);
    if (!name) {
      continue;
    }
    if (def_count < 64) {
      def_locs[def_count++] = node_get_location(name);
    } else {
      return 0; /* 超限放行：静态数组边界保护优先 */
    }
  }
  for (size_t idx = 0; idx < vec_get_size(prog); idx++) {
    node_t *stmt = (node_t *)vec_get(prog, idx);
    if (!stmt || verify_stmt_is_generic_def(stmt)) {
      continue;
    }
    if (scan_unmaterialized(stmt, def_locs, def_count)) {
      return 1;
    }
  }
  return 0;
}

/* desugar 出口细则（T6）：全树无 DEFER/FOREACH 语法节点残留——defer 已
   改写为普通 func + 退出点调用，foreach 已改写为索引 for。 */
static int scan_defer_foreach_residue(node_t *node) {
  if (!node) {
    return 0;
  }
  node_kind_t kind = node_get_kind(node);
  if (kind == CLUX_NODE_STMT_DEFER || kind == CLUX_NODE_STMT_FOREACH) {
    return 1;
  }
  size_t count = vec_get_size(node_get_children(node));
  for (size_t idx = 0; idx < count; idx++) {
    if (scan_defer_foreach_residue(node_get_child(node, idx))) {
      return 1;
    }
  }
  return 0;
}

static int verify_desugar_exit(node_t *tree) {
  int root = verify_root_form(tree);
  if (root != PASS_VERIFY_OK) {
    return root;
  }
  if (scan_defer_foreach_residue(tree)) {
    return PASS_VERIFY_CONTRACT;
  }
  return PASS_VERIFY_OK;
}

/* closure 出口细则（T7，delta-spec 5.15）：全树任意 STMT_FUNC 的
   FUNC_DECL 不再携带捕获表——闭包已退化为 env+callee 平面形态
   （$closure 协议吸收为 id 体系，capture_count>0 即违约）。 */
static int scan_capture_residue(node_t *node) {
  if (!node) {
    return 0;
  }
  if (node_get_kind(node) == CLUX_NODE_STMT_FUNC) {
    node_t *decl = stmt_func_node_get_func_decl(node);
    node_t *captures = decl ? func_decl_node_get_captures(decl) : NULL;
    if (captures && func_captures_node_get_capture_count(captures) > 0) {
      return 1;
    }
  }
  size_t count = vec_get_size(node_get_children(node));
  for (size_t idx = 0; idx < count; idx++) {
    if (scan_capture_residue(node_get_child(node, idx))) {
      return 1;
    }
  }
  return 0;
}

static int verify_closure_exit(node_t *tree) {
  int root = verify_root_form(tree);
  if (root != PASS_VERIFY_OK) {
    return root;
  }
  if (scan_capture_residue(tree)) {
    return PASS_VERIFY_CONTRACT;
  }
  return PASS_VERIFY_OK;
}

/* 显式化出口细则（T7a，delta-spec 5.15）：STMT_VAR 的 VALUE 为
   布尔/数值字面量 ⇒ TYPE 槽非空（挂载器已回填；字面量后缀补齐只在
   推断路径发生——显式类型 + 无后缀数值是合法输入，后缀完整性不是
   语义期 不变量，不检查）。 */
static int scan_var_unexplicit(node_t *node) {
  if (!node) {
    return 0;
  }
  if (node_get_kind(node) == CLUX_NODE_STMT_VAR) {
    vec_t *children = node_get_children(node);
    if (vec_get_size(children) >= (size_t)CLUX_STMT_VAR_FIRST_DECORATOR) {
      node_t *type_child = (node_t *)vec_get(children, CLUX_STMT_VAR_TYPE);
      node_t *value_child = (node_t *)vec_get(children, CLUX_STMT_VAR_VALUE);
      if (value_child && !type_child) {
        node_kind_t kind = node_get_kind(value_child);
        if (kind == CLUX_NODE_LITERAL_NUMERIC ||
            kind == CLUX_NODE_LITERAL_BOOLEAN) {
          return 1;
        }
      }
    }
  }
  size_t count = vec_get_size(node_get_children(node));
  for (size_t idx = 0; idx < count; idx++) {
    if (scan_var_unexplicit(node_get_child(node, idx))) {
      return 1;
    }
  }
  return 0;
}

/* lift 出口细则（T8，delta-spec 6.7/5.12）：模块作用域外无局部类型/
   函数声明——函数体内（含模块级 struct 方法体，in_func=1）出现
   STMT_FUNC 或类型声明（struct/union/enum/bitfield/interface/type）
   即违约（提升项已孤立移动至模块级，方法本体随 struct 留原地；扫描
   判定与 lift 收集器对偶：STMT_FUNC 切换体内域）。局部 var 不在列。 */
static int scan_local_decl(node_t *node, int in_func) {
  if (!node) {
    return 0;
  }
  node_kind_t kind = node_get_kind(node);
  if (in_func &&
      (kind == CLUX_NODE_STMT_FUNC || kind == CLUX_NODE_STMT_STRUCT ||
       kind == CLUX_NODE_STMT_UNION || kind == CLUX_NODE_STMT_ENUM ||
       kind == CLUX_NODE_STMT_BITFIELD || kind == CLUX_NODE_STMT_INTERFACE ||
       kind == CLUX_NODE_STMT_TYPE)) {
    return 1;
  }
  int child_in_func = in_func || kind == CLUX_NODE_STMT_FUNC;
  size_t count = vec_get_size(node_get_children(node));
  for (size_t idx = 0; idx < count; idx++) {
    if (scan_local_decl(node_get_child(node, idx), child_in_func)) {
      return 1;
    }
  }
  return 0;
}

static int verify_lift_exit(node_t *tree) {
  int root = verify_root_form(tree);
  if (root != PASS_VERIFY_OK) {
    return root;
  }
  if (scan_local_decl(tree, 0)) {
    return PASS_VERIFY_CONTRACT;
  }
  return PASS_VERIFY_OK;
}

/* method 出口细则（T9，delta-spec 6.7）：全树任意 STRUCT_MEMBERS 直接
   子级无 STMT_FUNC——struct 方法已全部搬运至模块级（调用点解析在
   mount 期已固化，树上 callee 为方法 id 叶的普通调用；func 值字段
   调用（"." callee 残留）不走方法糖，属通用 callee 求值路径，不在
   本契约内）。lift 之后模块级已无局部 struct，全树扫描兜底（物化
   实例体同样搬运）。 */
static int scan_struct_method_residue(node_t *node) {
  if (!node) {
    return 0;
  }
  if (node_get_kind(node) == CLUX_NODE_STMT_STRUCT) {
    node_t *decl = stmt_struct_node_get_struct_decl(node);
    node_t *body = decl ? struct_decl_node_get_body(decl) : NULL;
    vec_t *children = body ? node_get_children(body) : NULL;
    for (size_t idx = 0; children && idx < vec_get_size(children); idx++) {
      node_t *member = (node_t *)vec_get(children, idx);
      if (member && node_get_kind(member) == CLUX_NODE_STMT_FUNC) {
        return 1;
      }
    }
  }
  size_t count = vec_get_size(node_get_children(node));
  for (size_t idx = 0; idx < count; idx++) {
    if (scan_struct_method_residue(node_get_child(node, idx))) {
      return 1;
    }
  }
  return 0;
}

static int verify_method_exit(node_t *tree) {
  int root = verify_root_form(tree);
  if (root != PASS_VERIFY_OK) {
    return root;
  }
  if (scan_struct_method_residue(tree)) {
    return PASS_VERIFY_CONTRACT;
  }
  return PASS_VERIFY_OK;
}

/* raii anon 出口细则（T10a，delta-spec 6.7）：全树无匿名构造——
   EXPR_CONSTRUCT 的 TYPE 槽非 NULL（nonamed$N 已回填 + struct
   定义已追加 PROGRAM 末尾）。T2.3-c 拆三趟后本谓词归位表位 12
   （lifecycle/hoist 趟克隆不产构造，出口不重复检查）。零分配
   区间比较（与 verify_loc_eq 同风格）。 */
static int scan_construct_type_residue(node_t *node) {
  if (!node) {
    return 0;
  }
  if (node_get_kind(node) == CLUX_NODE_EXPR_CONSTRUCT) {
    vec_t *children = node_get_children(node);
    if (vec_get_size(children) <= (size_t)CLUX_EXPR_CONSTRUCT_TYPE ||
        !vec_get(children, CLUX_EXPR_CONSTRUCT_TYPE)) {
      return 1;
    }
  }
  size_t count = vec_get_size(node_get_children(node));
  for (size_t idx = 0; idx < count; idx++) {
    if (scan_construct_type_residue(node_get_child(node, idx))) {
      return 1;
    }
  }
  return 0;
}

/* raii lifecycle 出口细则（T10b，delta-spec 6.7 表行 6）：无
   #dispose builtin 残留——单实参的 #dispose(x) 已全部脱糖为
   $dispose$T(x[.&]) 或按谓词退化为裸实参（判定与
   raii_is_dispose_builtin 镜像：名字区间文本 "dispose" + 实参恰
   1；零分配区间比较，与 verify_loc_eq 同风格）。 */
static int scan_dispose_residue(node_t *node) {
  if (!node) {
    return 0;
  }
  if (node_get_kind(node) == CLUX_NODE_EXPR_BUILTIN &&
      builtin_node_get_arg_count(node) == 1) {
    node_t *name = builtin_node_get_name(node);
    const location_t *loc = name ? node_get_location(name) : NULL;
    if (loc && loc->begin.offset && loc->end.offset &&
        (size_t)(loc->end.offset - loc->begin.offset) == 7 &&
        memcmp(loc->begin.offset, "dispose", 7) == 0) {
      return 1;
    }
  }
  size_t count = vec_get_size(node_get_children(node));
  for (size_t idx = 0; idx < count; idx++) {
    if (scan_dispose_residue(node_get_child(node, idx))) {
      return 1;
    }
  }
  return 0;
}

/* raii 出口细则（批C，§3.15.5 退化邻接契约）：四条退化路径（var 定义
   槽/实参/字段/return）发射的 $tmp$init$N var 满足邻接形态——VALUE
   是 undefined 字面量 + 下一非 NULL 兄弟是钩子调用语句（STMT_EXPR
   包裹 EXPR_CALL）且首实参为同名 ".&" 取址。用户源码无法产出该前缀
   名（$ 为 lexer 保留），零假阳性；var 定义槽退化（用户名目标位）
   不可与用户手写 undefined var 区分，不在本契约覆盖面。零分配区间
   比较（与 verify_loc_eq 同风格）。 */
static int scan_lifecycle(node_t *node) {
  if (!node) {
    return 0;
  }
  if (node_get_kind(node) == CLUX_NODE_STMT_VAR) {
    node_t *name = stmt_var_node_get_name(node);
    const location_t *name_loc = name ? node_get_location(name) : NULL;
    if (name_loc && name_loc->begin.offset && name_loc->end.offset &&
        (size_t)(name_loc->end.offset - name_loc->begin.offset) >= 10 &&
        memcmp(name_loc->begin.offset, "$tmp$init$", 10) == 0) {
      node_t *value = stmt_var_node_get_value(node);
      if (!value || node_get_kind(value) != CLUX_NODE_LITERAL_UNDEFINED) {
        return 1;
      }
      node_t *parent = node_get_parent(node);
      vec_t *siblings = parent ? node_get_children(parent) : NULL;
      size_t self_idx = 0;
      size_t count = siblings ? vec_get_size(siblings) : 0;
      int found = 0;
      for (size_t idx = 0; idx < count; idx++) {
        if ((node_t *)vec_get(siblings, idx) == node) {
          self_idx = idx;
          found = 1;
          break;
        }
      }
      node_t *next = NULL;
      for (size_t idx = found ? self_idx + 1 : count; idx < count; idx++) {
        node_t *cand = (node_t *)vec_get(siblings, idx);
        if (cand) {
          next = cand;
          break;
        }
      }
      if (!next || node_get_kind(next) != CLUX_NODE_STMT_EXPR) {
        return 1;
      }
      node_t *call = stmt_expr_node_get_expr(next);
      if (!call || node_get_kind(call) != CLUX_NODE_EXPR_CALL ||
          call_node_get_arg_count(call) == 0) {
        return 1;
      }
      node_t *self_arg = call_node_get_arg(call, 0);
      if (!self_arg || node_get_kind(self_arg) != CLUX_NODE_EXPR_BINARY) {
        return 1;
      }
      node_t *sym = binary_node_get_symbol(self_arg);
      const location_t *sym_loc = sym ? node_get_location(sym) : NULL;
      if (!sym_loc || !sym_loc->begin.offset || !sym_loc->end.offset ||
          (size_t)(sym_loc->end.offset - sym_loc->begin.offset) != 2 ||
          memcmp(sym_loc->begin.offset, ".&", 2) != 0) {
        return 1;
      }
      node_t *left = binary_node_get_left(self_arg);
      if (!left ||
          !verify_loc_eq(left ? node_get_location(left) : NULL, name_loc)) {
        return 1;
      }
    }
  }
  size_t count = vec_get_size(node_get_children(node));
  for (size_t idx = 0; idx < count; idx++) {
    if (scan_lifecycle(node_get_child(node, idx))) {
      return 1;
    }
  }
  return 0;
}

/* T2.3-c（US202612090001 §2.7）：raii 拆三趟后 raii 旧单趟出口按
   趟位拆分——anon 出口（表位 12）查构造 TYPE 回填；lifecycle 出口
   （表位 13）查 #dispose 脱糖 + 退化邻接（$tmp$init$N 本趟产物）；
   hoist 出口（表位 14）= 旧 raii 单趟出口全组合——lifecycle 趟
   产物上的 scan_lifecycle 在 hoist 出口仍成立：多实参钩子调用的
   其余实参可携带裸构造（按值拷入 callee 形参析构兜底），hoist 对
   $tmp$init$ 消费语句（hoist_is_tmp_init_consumer）保守直通不
   捕获发射，不插语句，邻接保持。 */
static int verify_anon_exit(node_t *tree) {
  int root = verify_root_form(tree);
  if (root != PASS_VERIFY_OK) {
    return root;
  }
  if (scan_construct_type_residue(tree)) {
    return PASS_VERIFY_CONTRACT;
  }
  return PASS_VERIFY_OK;
}

static int verify_lifecycle_exit(node_t *tree) {
  int root = verify_root_form(tree);
  if (root != PASS_VERIFY_OK) {
    return root;
  }
  if (scan_dispose_residue(tree)) {
    return PASS_VERIFY_CONTRACT;
  }
  if (scan_lifecycle(tree)) {
    return PASS_VERIFY_CONTRACT;
  }
  return PASS_VERIFY_OK;
}

static int verify_hoist_exit(node_t *tree) {
  int root = verify_root_form(tree);
  if (root != PASS_VERIFY_OK) {
    return root;
  }
  if (scan_construct_type_residue(tree)) {
    return PASS_VERIFY_CONTRACT;
  }
  if (scan_dispose_residue(tree)) {
    return PASS_VERIFY_CONTRACT;
  }
  if (scan_lifecycle(tree)) {
    return PASS_VERIFY_CONTRACT;
  }
  return PASS_VERIFY_OK;
}

/* T1.4（US202612090001 §2.9）：typecheck 演算与 T7a 挂载从 语义期 内部
   出列为 typecheck 层（T2.2 起表位 7）后，solidify 出口止步 ⑥ 固化树——
   var 显式化（TYPE 槽回填）经 mount 读 typecheck 的 type_results 完成，
   故在 ⑥ 固化树产物上 scan_var_unexplicit 必违约。本谓词即固化树出
   口版（原 verify_typecheck_exit 去掉显式化子谓词），显式化检查随
   typecheck 后移至 typecheck 行（表位 7）。 */
static int verify_solidify_exit(node_t *tree) {
  int root = verify_root_form(tree);
  if (root != PASS_VERIFY_OK) {
    return root;
  }
  if (scan_comptime_residue(tree)) {
    return PASS_VERIFY_CONTRACT;
  }
  if (scan_generic_residue(tree)) {
    return PASS_VERIFY_CONTRACT;
  }
  return PASS_VERIFY_OK;
}

static int verify_typecheck_exit(node_t *tree) {
  int root = verify_root_form(tree);
  if (root != PASS_VERIFY_OK) {
    return root;
  }
  if (scan_comptime_residue(tree)) {
    return PASS_VERIFY_CONTRACT;
  }
  if (scan_generic_residue(tree)) {
    return PASS_VERIFY_CONTRACT;
  }
  if (scan_var_unexplicit(tree)) {
    return PASS_VERIFY_CONTRACT;
  }
  return PASS_VERIFY_OK;
}

/* 擦除趟出口细则（US202612080001 E-0 → US202612150001 M1-2 收窄）：
   检查后产物零 out 前缀残留——类型表达式 out 前缀节点（BINARY + LEFT
   NULL + SYMBOL 'out'）不得存活（零分配区间比较，scan_lifecycle 同
   风格）。#out 内建已删除（R3）：干净树中 '#out' 在 typecheck 走
   unknown-builtin 诊断不进本趟，原 EXPR_BUILTIN 残留段删除。 */
static int scan_out_residue(node_t *node) {
  if (!node) {
    return 0;
  }
  if (node_get_kind(node) == CLUX_NODE_EXPR_BINARY &&
      binary_node_get_left(node) == NULL) {
    node_t *sym = binary_node_get_symbol(node);
    const location_t *sym_loc = sym ? node_get_location(sym) : NULL;
    if (sym_loc && sym_loc->begin.offset && sym_loc->end.offset &&
        (size_t)(sym_loc->end.offset - sym_loc->begin.offset) == 3 &&
        memcmp(sym_loc->begin.offset, "out", 3) == 0) {
      return 1;
    }
  }
  size_t count = vec_get_size(node_get_children(node));
  for (size_t idx = 0; idx < count; idx++) {
    if (scan_out_residue(node_get_child(node, idx))) {
      return 1;
    }
  }
  return 0;
}

static int verify_erase_out_exit(node_t *tree) {
  int root = verify_root_form(tree);
  if (root != PASS_VERIFY_OK) {
    return root;
  }
  if (scan_out_residue(tree)) {
    return PASS_VERIFY_CONTRACT;
  }
  return PASS_VERIFY_OK;
}

/* 退化趟出口细则（#547 class 纯化）：产出树零 class 形态残留——
   STMT_CLASS 语句壳、EXPR_CLASS_DECL 声明本体、CLASS_MEMBERS/
   CLASS_MEMBER 成员包装四 kind 均不得存活（kind 扫描，scan_out_residue
   同风格）。class 至此退化为纯 sema 侧概念（cbe 消费面零 class
   可见）。 */
static int scan_class_residue(node_t *node) {
  if (!node) {
    return 0;
  }
  switch (node_get_kind(node)) {
  case CLUX_NODE_STMT_CLASS:
  case CLUX_NODE_EXPR_CLASS_DECL:
  case CLUX_NODE_CLASS_MEMBERS:
  case CLUX_NODE_CLASS_MEMBER:
    return 1;
  default:
    break;
  }
  size_t count = vec_get_size(node_get_children(node));
  for (size_t idx = 0; idx < count; idx++) {
    if (scan_class_residue(node_get_child(node, idx))) {
      return 1;
    }
  }
  return 0;
}

static int verify_classdown_exit(node_t *tree) {
  int root = verify_root_form(tree);
  if (root != PASS_VERIFY_OK) {
    return root;
  }
  if (scan_class_residue(tree)) {
    return PASS_VERIFY_CONTRACT;
  }
  return PASS_VERIFY_OK;
}

/* 契约表（delta-spec 6.7，US202612180001 起四段模型 20 行）：行 =
   pipeline 表位（1..5=语义期五原位层 comptime/decorate/classext/
   classhook/classflat（轻契约：根形态——原位变换的中间态无逐层出口
   谓词，语义期出口细则统一挂 solidify 出口）、6=solidify（⑥ 固化树
   出口）、7=typecheck（typecheck 演算 + T7a 挂载，出口=旧 语义期
   完整出口）、8..11=归一期 desugar..method、12..14=raii
   anon/lifecycle/hoist（T2.3-c 拆三趟，旧 raii 单趟出口按趟位拆分）、
   15=检查期、16=标注擦除趟、17=unused 检查层
   （US202612180001 §2.3 D3）、18=class 退化趟（#547，自 17 顺移）、
   19=prune 输出期剪枝层（US202612180001 §2.3 D3/§2.5 D5））+
   输出期（作用于 pipeline_output 前的 final 树）。T1.4
   （US202612090001 §2.9）拆出 verify_solidify_exit：显式化子谓词随
   typecheck 出列后移 typecheck 行；批3 命名迁移时谓词名对齐层名。 */
typedef int (*pass_verify_fn)(node_t *tree);
static const pass_verify_fn g_pass_verify[] = {
    verify_root_form, /* comptime: 段收敛 prologue + ③④ comptime 摘除/
                         剪枝/展开（T2.2 轻契约，中间态无出口谓词） */
    verify_root_form, /* decorate: ④ 装饰器材质化（T2.2 轻契约） */
    verify_root_form, /* classext: ②c extends 成员迁移展开（T2.2 轻契约）*/
    verify_root_form, /* classhook: ②b 门禁 + ②d 四钩子合成（T2.2 轻契约）*/
    verify_root_form, /* classflat: ②e 成员平铺（T2.2 轻契约） */
    verify_solidify_exit, /* solidify: 无 comptime var/if/foreach 残留
                            （T2/T3）+ 无未物化泛型使用点（T4）；
                            产物止步 ⑥ 固化树（T1.4） */
    verify_typecheck_exit, /* typecheck: +字面量初值 var 全显式化（T7a，
                            mount 读 typecheck type_results 原位回填）——
                            即旧 语义期 完整出口契约 */
    verify_desugar_exit,   /* desugar: 无 DEFER/FOREACH 语法节点（T6） */
    verify_closure_exit,   /* closure: +闭包仅存 env+callee 平面形态（T7） */
    verify_lift_exit,      /* lift: +模块作用域外无局部类型/函数声明（T8） */
    verify_method_exit,    /* method: +STRUCT_MEMBERS 内无 STMT_FUNC（T9） */
    verify_anon_exit,      /* raii anon: +无匿名构造（T10a——TYPE 槽
                             回填 + 空壳追加，IN_PLACE 原位） */
    verify_lifecycle_exit, /* raii lifecycle: +无 #dispose 残留
                                 （T10b 脱糖/退化裸实参）+退化邻接
                                 （$tmp$init$N，本趟产物） */
    verify_hoist_exit,     /* raii hoist: =旧 raii 完整出口——构造/#
                             dispose/退化邻接三谓词全组合（lift 提升/
                             unwind/三表合成零破坏，§2.7.4） */
    verify_root_form, /* 检查期: flowcheck 零变换（只检不改，T11 实装），
                            树契约同 raii 出口；名字/类型/DFA/$ 检查零错误
                            经 diag 通道，pipeline_output 出口守卫拒绝
                            带错树 */
    verify_erase_out_exit, /* 擦除趟: out 前缀标注零残留（E-0 实装，
                            US202612080001 delta-design §2.6，M1-2 收窄
                            删 #out 段）——out 修饰仅检查期存活，产物与
                            无标注版本同构（运行期零变化的编译期延伸） */
    verify_root_form, /* unused 检查层: 零新增 ERROR（warning 不计）
                            ——死闭包报根 + 未读形参 warning 走 diag 通
                            道；可达函数未读形参 discard 首插仅改函数
                            体内形态（T2.3 实装；US202612180001
                            delta-design §2.3 D3——根形态不变式） */
    verify_classdown_exit, /* 退化趟: class 形态零残留（#547）——
                            STMT_CLASS/EXPR_CLASS_DECL/CLASS_MEMBERS/
                            CLASS_MEMBER 四 kind 均不得存活，class
                            至此纯 sema 侧（cbe 零 class 可见） */
    verify_root_form, /* prune 剪枝层: 只摘 children 指针不逐节点销毁
                            （随包 arena 批回收，§2.5 D5）；类型声明
                            不剪、id 叶零改写（T3.2 实装，占位期
                            identity 树契约=根形态不变式） */
    verify_root_form, /* 输出期: 6.5 产物契约在 pass_output 内校验
                            （T11 实装）——$f$ id 叶全消解（5.15.1.6）、
                            $t$ 逃逸/internal error 快败、synthetic 叶文本
                            re-own 产物自持；违约定 diag 不产坏树 */
};

int pass_verify(int pass_id, node_t *tree) {
  size_t rows = sizeof(g_pass_verify) / sizeof(g_pass_verify[0]);
  if (pass_id < 1 || (size_t)pass_id > rows) {
    return PASS_VERIFY_BAD_ID;
  }
  return g_pass_verify[pass_id - 1](tree);
}

const char *pass_verify_message(int result) {
  switch (result) {
  case PASS_VERIFY_OK:
    return "ok";
  case PASS_VERIFY_BAD_ID:
    return "unknown pipeline pass";
  case PASS_VERIFY_NULL_TREE:
    return "pipeline produced an empty tree";
  case PASS_VERIFY_BAD_ROOT:
    return "pipeline lost the program root";
  case PASS_VERIFY_CONTRACT:
    return "pipeline pass contract violation";
  }
  return NULL;
}
