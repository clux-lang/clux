#include "sema/sema_internal.h"
#include "sema/pass_ctx.h"
#include "sema/onion.h"
#include "sema/pipeline.h"
#include "core/string.h"
#include "engine/diag.h"
#include "engine/error.h"
#include "engine/func.h"
#include "engine/qualifier.h"
#include "engine/scope.h"
#include "engine/type.h"
#include "engine/value.h"
#include "exec/call.h"
#include "exec/exec.h"
#include "exec/expr.h"
#include "exec/stmt.h"
#include "parser/node_assign.h"
#include "parser/node_binary.h"
#include "parser/node_builtin.h"
#include "parser/node_call.h"
#include "parser/node_class_decl.h"
#include "parser/node_class_member.h"
#include "parser/node_construct.h"
#include "parser/node_construct_field.h"
#include "parser/node_decorator.h"
#include "parser/node_field.h"
#include "parser/node_func_capture.h"
#include "parser/node_func_decl.h"
#include "parser/node_func_param.h"
#include "parser/node_func_type.h"
#include "parser/node_generic_param.h"
#include "parser/node_group.h"
#include "parser/node_interface_decl.h"
#include "parser/node_literal.h"
#include "parser/node_program.h"
#include "parser/node_rest.h"
#include "parser/node_slice.h"
#include "parser/node_stmt_bitfield.h"
#include "parser/node_stmt_block.h"
#include "parser/node_stmt_class.h"
#include "parser/node_stmt_enum.h"
#include "parser/node_stmt_expr.h"
#include "parser/node_stmt_foreach.h"
#include "parser/node_stmt_func.h"
#include "parser/node_stmt_if.h"
#include "parser/node_stmt_interface.h"
#include "parser/node_stmt_struct.h"
#include "parser/node_stmt_type.h"
#include "parser/node_stmt_union.h"
#include "parser/node_stmt_var.h"
#include "parser/node_struct_decl.h"
#include "parser/node_struct_member.h"
#include "parser/node_subscript.h"
#include "parser/node_ternary.h"
#include "parser/node_tuple.h"
#include "parser/node_union.h"
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

/* 语义期共享助手宿主（T2.2 拆层后定位）：本文件承载六线性层
   （comptime/decorate/classext/classhook/classflat/solidify.c，按
   delta-design §2.7 层序编排）与 install/instantiate 段层共同引用的
   变换函数实现，外加
   fixpoint 段层本体与跨轮状态回收（pass_semantic_abort）。层契约与
   类型/声明见 sema_internal.h；层编排见 pipeline.c g_pipeline 表。
   以下步骤①-⑥ 全景注释保留原 语义期 算法语义描述（各层实现的
   共同语义基准）。
   ① 建 exec-1 独立环境（create_clux_context + 调用执行器安装）；
   ② 按源码序遍历 PROGRAM 顶层（工作队列式）——类型/函数级声明
   （func/type/enum/union/struct/bitfield/interface）经 exec_node 安装
   进 exec-1，comptime var 同经 exec_node 求值+登记（函数调用/构造等
   复杂初值天然覆盖）；普通 var/import/extern 不安装（保持 comptime
   引用普通 var 报错的旧语义）。顶层 comptime if 原位解析：臂块语句
   逐条拼接升为模块级后按序接续处理（臂内声明安装/臂内 comptime var
   求值/嵌套 comptime 递归，交织语义）；顶层 comptime foreach 校验+
   展开为单个 STMT_BLOCK 占位（沿旧 generic clone 形态）。
   ②b 泛型单态化不动点（T4，§2.3 复合交织形态）：② 的安装循环
   外包不动点外层——每轮 = 安装段（游标续跑 prog 尾）→ 顶层泛型
   定义收集 → 全树使用点收集（下标显实参 + 泛型函数调用推导，泛型
   定义语句本身跳过——体内自引用由物化克隆器自引用折叠钩子消费）
   → pending 实例体物化拼接 prog 尾（合成名 base$arg1$...，去重键
   = 合成名；拼了体则再来一轮，实例体内引用其他泛型的使用点经形参
   代换后成显形下标，靠下一轮登记驱动收敛）。收敛后使用点折叠为
   实例名 identifier（推导 CALL 只换 callee 叶）、被消费泛型定义
   摘除（无实例模板保留，复合实参 W[*i32] 运行期实例化兜底）。
   实例上限 1024 / 轮次上限 64 防发散，超限 internal error。
   ②c extends 成员迁移展开（#409，delta-design §2.4）：仅
   class extends class——基类成员（含私有，pub 标志随 CLASS_MEMBER
   包装保留）深克隆前置拼进子类 BODY 头部，同名方法覆盖/同名属性
   遮罩（子类体后写者胜，类型可不同——属性是类型命名空间全局值，
   重写不触实例布局，2026-12-05 裁决）、同名字段/子类型报布局冲突、
   环检测按展开路径名字栈；展开前先递归展开基类（链式迁移），展开
   后清 EXTENDS 槽——固化树上无继承链信息（desugar..hoist/输出零感知）。
   ②d class 四钩子默认合成（#410，delta-spec §5.16.1-3/4/5）：无显式
   __init__ 合成默认构造（全字段含私有按声明序作参数 + 逐字段赋值）；
   无显式 __init_copy__/__assign__ 合成同体递归（逐字段 self.f = o.f，
   全非 class 字段即 memcpy 等价的源头折算）；无显式 __dispose__ 合成
   递归体（仅 class 值字段 #dispose(self.f)，全非 class 字段退化空体）。
   显式定义覆盖（对应合成体不生成），②c 迁入的继承方法天然按显式
   判定；带 generics 的 class 不合成（实例体合成留后续批次）。
   ③ comptime var 定义从顶层摘除；④ 全树清扫——函数体内等嵌套位的
   comptime if 剪枝（exec-1 环境完整后统一求条件，匹配旧收集时序）/
   comptime foreach 逐元素展开（迭代变量源子树克隆替换）/ 普通 var
   装饰器材质化（func 值→value 槽改写调用链、标记值→透传、TDZ 无
   初值→静默消费；func/type 级声明装饰器本批不动树，切换批收编）；
   ⑤ 全树 LITERAL_IDENTIFIER 按名命中 exec-1 常量表折叠为字面量
   （沿用旧 sema_const_use_collect 按名折叠语义，声明名槽位边缘情形
   同旧不细化）；⑥ 纯深克隆经 arena 门面产固化树（零变换，仅换
   分配通道）。T1.4 起 typecheck 演算与 T7a 收尾挂载出列为管线第 2
   表位 typecheck 层（pass_typecheck，typecheck.c），本 pass 产物止步
   固化树。
   本 pass 无论成败消耗输入树：产物归 ctx->arena，工作树/detached
   节点/exec-1 全部就地销毁。错误经 ctx->engine 上报（exec-1 的 diag
   与真 error 值搬运转发，参照 check_error_diag/pipeline_diag_first）。 */

/* STMT_VAR 的 COMPTIME 槽非 NULL 即 comptime var（旧 sema 同判据）。 */
int comptime_is_var(node_t *stmt) {
  return stmt && node_get_kind(stmt) == CLUX_NODE_STMT_VAR &&
         stmt_var_node_get_comptime(stmt) != NULL;
}

/* 类型/函数级声明安装名单：名字与类型经 exec_node 进入 exec-1 的
   作用域（后续 comptime 引用按名 lookup 命中）。普通 var 不在名单
   ——模块级安装只含名字/类型/函数（2026-11-29 定夺）。 */
static int is_decl_stmt(node_kind_t kind) {
  switch (kind) {
  case CLUX_NODE_STMT_FUNC:
  case CLUX_NODE_STMT_TYPE:
  case CLUX_NODE_STMT_ENUM:
  case CLUX_NODE_STMT_UNION:
  case CLUX_NODE_STMT_STRUCT:
  case CLUX_NODE_STMT_CLASS:
  case CLUX_NODE_STMT_BITFIELD:
  case CLUX_NODE_STMT_INTERFACE:
    return 1;
  default:
    return 0;
  }
}

/* T2.2 编译器合成声明判别（跨 run 安装护栏，US202612160001）：物化体
   （Base$Args）等合成声明名字含 '$'（内部 id 协议——用户名禁用 $，
   名字合成三分法规范）。pipe_ctx 栈局部跨 run 重建，round==1 源前缀
   护栏对编排器复跑失效——树上已含尾插物化体，exec-1 与模块表隔离，
   物化体内跨模块字段（mod::Inst）进安装段必报 undeclared。合成声明
   一律不进安装段（与单 run 内物化体不安装语义一致）。 */
static int is_synthetic_decl_stmt(allocator_t *allocator, node_t *stmt) {
  node_t *name = NULL;
  switch (node_get_kind(stmt)) {
  case CLUX_NODE_STMT_TYPE:
    name = stmt_type_node_get_name(stmt);
    break;
  case CLUX_NODE_STMT_FUNC: {
    node_t *decl = stmt_func_node_get_func_decl(stmt);
    name = decl ? func_decl_node_get_name(decl) : NULL;
    break;
  }
  case CLUX_NODE_STMT_STRUCT: {
    node_t *decl = stmt_struct_node_get_struct_decl(stmt);
    name = decl ? struct_decl_node_get_name(decl) : NULL;
    break;
  }
  case CLUX_NODE_STMT_CLASS: {
    node_t *decl = stmt_class_node_get_class_decl(stmt);
    name = decl ? class_decl_node_get_name(decl) : NULL;
    break;
  }
  default:
    return 0;
  }
  if (!name) {
    return 0;
  }
  char *text = location_get(node_get_location(name), allocator);
  if (!text) {
    return 0;
  }
  int synthetic = strchr(text, '$') != NULL;
  allocator_free(allocator, (void **)&text);
  return synthetic;
}

/* 模块值镜像名单（US202612170001 T3.1）：install 层内提取参与 engine
   侧模块 scope 镜像的名字——仅 STMT_FUNC（func_decl 名字叶）与
   STMT_VAR（名字叶，comptime 判别由调用方掌握）。名字叶形态为
   SYMBOL/LITERAL_IDENTIFIER 且无 children 的静态叶子；其他 kind/形态
   返回 NULL，完全不参与镜像与跨 run 缓存短路（零回归面）。通道拷贝
   持有，调用方释放。 */
static char *install_mirror_name(allocator_t *channel, node_t *stmt) {
  node_t *name_node = NULL;
  node_kind_t kind = node_get_kind(stmt);
  if (kind == CLUX_NODE_STMT_FUNC) {
    node_t *decl = stmt_func_node_get_func_decl(stmt);
    name_node = decl ? func_decl_node_get_name(decl) : NULL;
  } else if (kind == CLUX_NODE_STMT_VAR) {
    name_node = stmt_var_node_get_name(stmt);
  }
  if (!name_node) {
    return NULL;
  }
  node_kind_t nk = node_get_kind(name_node);
  if ((nk != CLUX_NODE_SYMBOL && nk != CLUX_NODE_LITERAL_IDENTIFIER) ||
      vec_get_size(node_get_children(name_node)) != 0) {
    return NULL;
  }
  return location_get(node_get_location(name_node), channel);
}

/* engine 侧镜像白名单（数值/bool/浮点标量 POD）：数据为纯字节，跨
   context memcpy 后无需间接层即可安全读取；str 的 backing 指针与
   struct/func 的对象引用都指向 exec-1 分配的存储，镜像会悬挂，
   不在列（跳过镜像即跨 run 缓存 miss，走 exec-1 重评回退）。 */
static int mirror_scalar_pod_kind(clux_type_kind_t kind) {
  switch (kind) {
  case CLUX_TYPE_I8:
  case CLUX_TYPE_I16:
  case CLUX_TYPE_I32:
  case CLUX_TYPE_I64:
  case CLUX_TYPE_ISIZE:
  case CLUX_TYPE_U8:
  case CLUX_TYPE_U16:
  case CLUX_TYPE_U32:
  case CLUX_TYPE_U64:
  case CLUX_TYPE_USIZE:
  case CLUX_TYPE_F32:
  case CLUX_TYPE_F64:
  case CLUX_TYPE_BOOL:
    return 1;
  default:
    return 0;
  }
}

/* 真 error：type 为 ERROR 且非 shadow 占位（check.c check_is_real_error
   同判据）。 */
static int is_real_error(clux_value_t *value) {
  return value && clux_value_is_error(value) && !clux_value_is_shadow(value);
}

/* exec-1 错误搬运：exec 侧求值已报的 diag 取第一条转发进 ctx->
   engine（runner 已报错则不级联，故搬运后本 pass 直接失败返回）。 */
static int
fwd_exec1_diag(pipe_ctx_t *ctx, clux_context_t *exec1, node_t *anchor) {
  if (!clux_context_diag_has_error(exec1)) {
    return 0;
  }
  allocator_t *channel = clux_context_get_allocator(ctx->engine);
  string_t *text = clux_diag_to_string(
      (clux_diag_t *)clux_context_get_diag(exec1, 0), channel);
  clux_context_diag(ctx->engine,
                    CLUX_DIAG_ERROR,
                    node_get_location(anchor),
                    "%s",
                    text ? string_get_data(text) : "unknown error");
  if (text) {
    delete_string(&text);
  }
  return 1;
}

/* 真 error 值搬运（check_error_diag 同模式）：raw 里是 clux_error_t*，
   文案经 diag 入列 ctx->engine。 */
static void value_diag(pipe_ctx_t *ctx, node_t *anchor, clux_value_t *value) {
  clux_error_t *error = *(clux_error_t **)clux_value_get_raw(value, 0);
  clux_context_diag(ctx->engine,
                    CLUX_DIAG_ERROR,
                    node_get_location(anchor),
                    "%s",
                    error_get_message(error));
}

/* ---- T3：comptime if 剪枝 / comptime foreach 展开 / var 装饰器材质化 ---- */

static node_t *solidify_clone_pending(allocator_t *allocator,
                                      node_t *src,
                                      const char *subst_name,
                                      node_t *subst_src);
static node_t *solidify_render_literal(pipe_ctx_t *ctx,
                                       allocator_t *facade,
                                       clux_value_t *value,
                                       const location_t *ref);

/* CTFE 结果判真（旧 sema_const_truthy 同域）：BOOL 按布尔、INT 按窄宽
   读出非零、FLOAT 按数值非零；其余类型（STR/struct 等）不可作条件，
   返回 -1 交调用方报错（实现期校正，回写 delta-design）。 */
static int comptime_value_truthy(clux_value_t *value) {
  clux_type_t *type = clux_value_get_type(value);
  void *raw = clux_value_get_raw(value, 0);
  if (!raw) {
    return -1;
  }
  switch (clux_type_get_kind(type)) {
  case CLUX_TYPE_BOOL:
    return *(bool *)raw ? 1 : 0;
  case CLUX_TYPE_I8:
    return *(int8_t *)raw != 0;
  case CLUX_TYPE_I16:
    return *(int16_t *)raw != 0;
  case CLUX_TYPE_I32:
    return *(int32_t *)raw != 0;
  case CLUX_TYPE_I64:
    return *(int64_t *)raw != 0;
  case CLUX_TYPE_ISIZE:
    return *(intptr_t *)raw != 0;
  case CLUX_TYPE_U8:
    return *(uint8_t *)raw != 0;
  case CLUX_TYPE_U16:
    return *(uint16_t *)raw != 0;
  case CLUX_TYPE_U32:
    return *(uint32_t *)raw != 0;
  case CLUX_TYPE_U64:
    return *(uint64_t *)raw != 0;
  case CLUX_TYPE_USIZE:
    return *(size_t *)raw != 0;
  case CLUX_TYPE_F32:
    return *(float *)raw != 0.0f;
  case CLUX_TYPE_F64:
    return *(double *)raw != 0.0;
  default:
    return -1;
  }
}

/* comptime if 解析（§2.5）：沿 else-if 链（ELSE 槽为嵌套 COMPTIME_IF）
   在 exec-1 逐条件求值追到最终选中臂；命中臂从外壳 if 槽位摘下
   （槽置 NULL，所有权移交调用方），假臂无 else 返回 *out_arm=NULL=
   整条摘除。条件求值 error / 值不可判真 → ERROR diag 中止。
   返回 0 成功 / -1 失败（diag 已报）。 */
int comptime_resolve_if(pipe_ctx_t *ctx,
                        clux_context_t *exec1,
                        node_t *stmt,
                        node_t **out_arm) {
  node_t *cur = stmt;
  *out_arm = NULL;
  while (node_get_kind(cur) == CLUX_NODE_STMT_COMPTIME_IF) {
    node_t *cond = stmt_if_node_get_condition(cur);
    if (!cond) {
      clux_context_diag(ctx->engine,
                        CLUX_DIAG_ERROR,
                        node_get_location(cur),
                        "comptime if requires a condition");
      return -1;
    }
    clux_value_t *value = exec_operand(exec1, cond);
    if (fwd_exec1_diag(ctx, exec1, cond)) {
      return -1;
    }
    if (is_real_error(value)) {
      value_diag(ctx, cond, value);
      return -1;
    }
    int truthy = value ? comptime_value_truthy(value) : -1;
    if (truthy < 0) {
      clux_context_diag(ctx->engine,
                        CLUX_DIAG_ERROR,
                        node_get_location(cond),
                        "comptime if condition is not a compile-time bool, "
                        "int, or float value");
      return -1;
    }
    int take_then = truthy != 0;
    node_t *arm =
        take_then ? stmt_if_node_get_then(cur) : stmt_if_node_get_else(cur);
    if (!arm) {
      *out_arm = NULL; /* 假臂无 else：整条摘除 */
      return 0;
    }
    if (node_get_kind(arm) != CLUX_NODE_STMT_COMPTIME_IF) {
      /* 选中臂脱离外壳（未选臂随外壳销毁由调用方负责） */
      node_set_child(
          cur, take_then ? CLUX_STMT_IF_THEN : CLUX_STMT_IF_ELSE, NULL);
      *out_arm = arm;
      return 0;
    }
    cur = arm; /* else-if 链：嵌套 COMPTIME_IF 继续解析 */
  }
  *out_arm = cur;
  return 0;
}

/* 名字形态（旧 sema_node_is_name_form 同判据）：零 children 且
   SYMBOL / LITERAL_IDENTIFIER。 */
static int sema_is_name_form(node_t *node) {
  return node && vec_get_size(node_get_children(node)) == 0 &&
         (node_get_kind(node) == CLUX_NODE_SYMBOL ||
          node_get_kind(node) == CLUX_NODE_LITERAL_IDENTIFIER);
}

/* comptime foreach 展开（§2.6）：校验 iterable 为 EXPR_TUPLE 字面、
   迭代变量为名字形态（两违约沿用旧 walk 文案），随后逐元素克隆 body
   （迭代变量按名替换为元素源子树克隆，文本匹配无遮蔽分析——挂起态
   同旧 subst 协议），克隆体插入 siblings 的 at 起始位置（原位顶替
   foreach 语句；调用方须先摘下 foreach 本体）。
   返回 0 成功 / -1 失败（diag 已报）。 */
int comptime_expand_foreach(pipe_ctx_t *ctx,
                            allocator_t *channel,
                            node_t *stmt,
                            vec_t *siblings,
                            size_t at) {
  node_t *iterable = stmt_foreach_node_get_iterable(stmt);
  if (!iterable || node_get_kind(iterable) != CLUX_NODE_EXPR_TUPLE) {
    clux_context_diag(ctx->engine,
                      CLUX_DIAG_ERROR,
                      node_get_location(stmt),
                      "comptime foreach requires a tuple literal iterable");
    return -1;
  }
  if (!sema_is_name_form(stmt_foreach_node_get_name(stmt))) {
    clux_context_diag(ctx->engine,
                      CLUX_DIAG_ERROR,
                      node_get_location(stmt),
                      "comptime foreach requires an identifier iteration "
                      "variable");
    return -1;
  }
  node_t *body = stmt_foreach_node_get_body(stmt);
  if (!body) {
    return 0; /* 容错：无体无可展开 */
  }
  char *name = location_get(node_get_location(stmt_foreach_node_get_name(stmt)),
                            channel);
  if (!name) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return -1;
  }
  vec_t *elems = node_get_children(iterable);
  size_t inserted = 0;
  for (size_t idx = 0; idx < vec_get_size(elems); idx++) {
    node_t *elem = (node_t *)vec_get(elems, idx);
    if (!elem) {
      continue;
    }
    node_t *copy = solidify_clone_pending(channel, body, name, elem);
    if (!copy) {
      allocator_free(channel, (void **)&name);
      clux_context_diag(
          ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
      return -1;
    }
    vec_insert(siblings, at + inserted, copy);
    inserted++;
  }
  allocator_free(channel, (void **)&name);
  return 0;
}

/* 普通 var 装饰器材质化（exec_apply_decorator 协议，编译期计算裁决
   2026-11-28）：装饰器表达式经 exec-1 求值——func 值→value 槽改写为
   CALL(装饰器表达式克隆, 原值)（源码序链式 [[d1]][[d2]] v → d2(d1(v))，
   同 exec 应用序）；非 func 值（编译期标记）→ 透传，树无变化；
   TDZ（= undefined）/无初值→ 不求值不包装（同旧 exec 跳过语义）。
   处理后装饰器节点全部消费（语义期 出口无 var 装饰器残留）。
   求值 error → ERROR diag 中止。func/type 级声明装饰器不在本通道
   （运行期 exec 安装天然应用，切换批评估收编——delta-design 2.9）。
   模块级 var（module_level，D1 裁决 US202612190001）：材质化 CALL 后
   立即经 exec-1 求值整条链，VALUE 槽收窄为字面量；折叠结果不可字面
   量化 → ERROR diag 拒绝（携带变量名）。函数体内 CALL 合法（运行期
   表达式渲染），不收窄。
   返回 0 成功 / -1 失败（diag 已报）。 */
/* 被饰 var 源码名提取（诊断携带变量名用，validation §3.2）：
   名字节点 loc 文本经 channel 借出即还；无名/取空回退 "<unknown>"。 */
static void decorate_var_name_text(allocator_t *channel,
                                   node_t *var,
                                   char *buf,
                                   size_t cap) {
  snprintf(buf, cap, "<unknown>");
  node_t *name = stmt_var_node_get_name(var);
  if (!name) {
    return;
  }
  char *text = location_get(node_get_location(name), channel);
  if (!text) {
    return;
  }
  snprintf(buf, cap, "%s", text);
  allocator_free(channel, (void **)&text);
}

int decorate_var(pipe_ctx_t *ctx,
                 clux_context_t *exec1,
                 allocator_t *channel,
                 node_t *var,
                 bool module_level) {
  size_t count = stmt_var_node_get_decorator_count(var);
  if (count == 0) {
    return 0;
  }
  node_t *value = stmt_var_node_get_value(var);
  if (value && node_get_kind(value) != CLUX_NODE_LITERAL_UNDEFINED) {
    for (size_t idx = 0; idx < count; idx++) {
      node_t *dec = stmt_var_node_get_decorator(var, idx);
      node_t *expr = dec ? decorator_node_get_expr(dec) : NULL;
      if (!expr) {
        clux_context_diag(ctx->engine,
                          CLUX_DIAG_ERROR,
                          node_get_location(dec ? dec : var),
                          "decorator requires an expression");
        return -1;
      }
      clux_value_t *wrapper = exec_operand(exec1, expr);
      if (fwd_exec1_diag(ctx, exec1, expr)) {
        return -1;
      }
      if (is_real_error(wrapper)) {
        value_diag(ctx, expr, wrapper);
        return -1;
      }
      if (!wrapper) {
        clux_context_diag(ctx->engine,
                          CLUX_DIAG_ERROR,
                          node_get_location(expr),
                          "decorator evaluation failed");
        return -1;
      }
      if (clux_type_kind_unwrap(clux_value_get_type(wrapper)) !=
          CLUX_TYPE_FUNC) {
        continue; /* 标记值：透传消费 */
      }
      node_t *callee = solidify_clone_pending(channel, expr, NULL, NULL);
      node_t *call = create_call_node(channel);
      if (!callee || !call) {
        delete_node(&callee);
        delete_node(&call);
        clux_context_diag(
            ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
        return -1;
      }
      /* CALL loc 借装饰器表达式 + 标 synthetic（line/col 留原值供诊断
         定位）：typecheck 据此区分材质化形态与用户源码 CALL（delta-design
         问题 5——材质化为 CALL 节点留待 check 期解析，modvar 常量收窄
         对 synthetic CALL 放行）。 */
      location_t call_loc = *node_get_location(expr);
      location_mark_synthetic(&call_loc);
      node_set_location(call, &call_loc);
      call_node_set_callee(call, callee);
      call_node_add_arg(call, value);
      stmt_var_node_set_value(var, call);
      value = call;
      /* D1 折叠收窄（模块级专属）：材质化 CALL 后立即经 exec-1 求值
         整条链，VALUE 槽收窄为字面量（[[twice]] var x = 21 → 42i32）。
         链式装饰器逐轮折叠幂等（下轮实参即字面量）。折叠结果不可
         字面量化（func 值/struct 构造等）→ ERROR diag（含变量名与
         compile-time constant 引导）。 */
      if (module_level) {
        exec_call_install_executor(exec1);
        clux_value_t *folded = exec_operand(exec1, call);
        if (fwd_exec1_diag(ctx, exec1, call)) {
          return -1;
        }
        if (!folded) {
          clux_context_diag(
              ctx->engine,
              CLUX_DIAG_ERROR,
              node_get_location(expr),
              "decorated module-level initializer evaluation failed");
          return -1;
        }
        if (is_real_error(folded)) {
          value_diag(ctx, call, folded);
          return -1;
        }
        node_t *lit = solidify_render_literal(
            ctx, channel, folded, node_get_location(expr));
        if (!lit) {
          char vname[128];
          decorate_var_name_text(channel, var, vname, sizeof(vname));
          clux_context_diag(ctx->engine,
                            CLUX_DIAG_ERROR,
                            node_get_location(expr),
                            "decorated module-level variable '%s' initializer "
                            "must fold to a compile-time constant",
                            vname);
          return -1;
        }
        stmt_var_node_set_value(var, lit);
        delete_node(&call); /* 递归带走 callee 克隆与旧 value */
        value = lit;
      }
    }
  }
  /* 装饰器节点消费：逐个即删 + 槽位截断（node_resize_children 不释放，
     删除须显式先行）。 */
  for (size_t idx = 0; idx < count; idx++) {
    node_t *dec = stmt_var_node_get_decorator(var, idx);
    delete_node(&dec);
  }
  node_resize_children(var, CLUX_STMT_VAR_FIRST_DECORATOR);
  return 0;
}

/* func 面装饰器物化通道（US202612190002 态 a，T1.1 接线/T1.2 实装）：
   STMT_FUNC 带非空装饰器列表进入本通道——func 装饰器从态 b（透传出树、
   exec 运行期应用）收编为态 a（sema decorate 层编译期应用，与 var 面
   D1 同一「编译期确定性单次求值」语义）。局部面与模块级同通道物化
   （T0.7 裁决 2026-12-19：与局部泛型实例化同构——被饰函数值经求值
   创建不依赖运行期局部帧）。class 成员 方法面本批不动（T2 方法面批
   收编，parent=CLASS_MEMBER 短路）。
   泛型函数装饰器显式拒绝（T0.6 裁决）：invoke wrapper(f) 的 f 是
   func_template 值非 func 值，捕获静态化无保证；态 a 声明期一次性物化
   对类型依赖形态语义漂移（P14「泛型按实例计算」先例）；语料零命中。
   物化协议（delta-design D2/D3/D4/D5，T1.2-T1.5 实装）：
   - 主通道：exec-1 匿名求值被饰函数值（exec_func_decl_value，与运行期
     exec_stmt_func 同链）→ 逐装饰器真 invoke（exec_apply_decorator 复
     用，标记值透传按返回指针判等跳过）→ clux_func_get_ast 一跳回溯
     包装闭包体 → solidify_clone_pending 深克隆（ast 槽借 exec-1 输入
     树，借用纪律不得偷挂）。
   - 壳保留体替换（D2）：原 FUNC_DECL 壳全保留（名字/形参/返回类型），
     仅 BODY 槽换克隆闭包体——新体重绑原名。
   - 双实体（D5）：每轮前插改名实体 $decorated$<name>$N（pass_synth_name
     消歧）保当轮原体，前插位在父语句序列壳之前（声明序先于壳体引用）；
     多装饰器逐轮物化，第 N 轮被饰原体 = 第 N-1 轮产物，递归自引用经
     改名链终止（$decorated$f$N → … → 原体）。
   - 捕获静态化三分流（D4）：w 捕获逐项过编译期可知性门禁——被饰函数
     值捕获→$decorated$ 实体名引用替换（function 指针判等）；字面量捕
     获→inline 渲染（solidify_render_literal）；其余（运行期值/旁路 func
     值）→ ERROR（英文，含捕获名与函数名）。
   - 前插实体子树补扫：前插位移使 decorate_sweep 父循环游标跳过 orig
     位（重复落在壳位，消费后幂等无害），orig 子树嵌套装饰器由本点显
     式递归 decorate_sweep 补全（in_func 与壳同面）。
   返回 0 成功 / -1 失败（diag 已报）。 */
static node_t *decorate_synth_ident(allocator_t *channel,
                                    const char *text,
                                    const location_t *ref) {
  size_t len = strlen(text);
  node_t *leaf = create_node(channel, CLUX_NODE_LITERAL_IDENTIFIER);
  if (!leaf) {
    return NULL;
  }
  location_t loc = *ref;
  loc.begin.offset = text;
  loc.end.offset = text + len;
  location_mark_synthetic(&loc);
  node_set_location(leaf, &loc);
  return leaf;
}

/* T1.4 捕获静态化 + 体 clone（decorate_func 子步骤）：src_body 渐进再
   克隆逐捕获替换（每轮一个捕获名 → 替换源对），最终产出 channel 拥有
   的独立体。失败返回 NULL（diag 已报），中间克隆体即时销毁。 */
static node_t *decorate_func_clone_body(pipe_ctx_t *ctx,
                                        clux_context_t *exec1,
                                        allocator_t *channel,
                                        clux_value_t *wrapped,
                                        clux_value_t *decorated,
                                        node_t *w_ast,
                                        node_t *w_body,
                                        const char *orig_name,
                                        const char *fname) {
  node_t *cur = w_body;
  int owned = 0;
  node_t *captures_node = func_decl_node_get_captures(w_ast);
  node_t *cap_params =
      captures_node ? func_captures_node_get_capture(captures_node, 0) : NULL;
  size_t cap_count =
      cap_params ? func_params_node_get_param_count(cap_params) : 0;
  int failed = 0;
  for (size_t c = 0; !failed && c < cap_count; c++) {
    node_t *entry = func_params_node_get_param(cap_params, c);
    node_t *cname_node = entry ? func_param_node_get_name(entry) : NULL;
    char *cname = cname_node
                      ? location_get(node_get_location(cname_node), channel)
                      : NULL;
    if (!cname) {
      clux_context_diag(ctx->engine,
                        CLUX_DIAG_ERROR,
                        node_get_location(w_ast),
                        "decorator capture %zu requires a name",
                        c);
      failed = 1;
      break;
    }
    clux_value_t *cview = clux_context_func_capture(
        exec1, wrapped, cname, node_get_location(cname_node));
    if (clux_value_is_error(cview)) {
      value_diag(ctx, w_ast, cview);
      failed = 1;
    } else {
      node_t *subst = NULL;
      if (clux_type_kind_unwrap(clux_value_get_type(cview)) == CLUX_TYPE_FUNC) {
        if (clux_func_get_function(cview) ==
            clux_func_get_function(decorated)) {
          subst = decorate_synth_ident(
              channel, orig_name, node_get_location(cname_node));
        } else {
          clux_context_diag(ctx->engine,
                            CLUX_DIAG_ERROR,
                            node_get_location(cname_node),
                            "decorator capture '%s' of function '%s' must "
                            "reference the decorated function",
                            cname,
                            fname);
        }
      } else {
        subst = solidify_render_literal(
            ctx, channel, cview, node_get_location(cname_node));
        if (!subst) {
          clux_context_diag(ctx->engine,
                            CLUX_DIAG_ERROR,
                            node_get_location(cname_node),
                            "decorator capture '%s' of function '%s' must be "
                            "a compile-time known value",
                            cname,
                            fname);
        }
      }
      if (subst) {
        node_t *next = solidify_clone_pending(channel, cur, cname, subst);
        delete_node(&subst);
        if (next) {
          if (owned) {
            delete_node(&cur);
          }
          cur = next;
          owned = 1;
        } else {
          failed = 1;
        }
      } else {
        failed = 1;
      }
    }
    allocator_free(channel, (void **)&cname);
  }
  if (failed) {
    if (owned) {
      delete_node(&cur);
    }
    return NULL;
  }
  node_t *out = solidify_clone_pending(channel, cur, NULL, NULL);
  if (owned) {
    delete_node(&cur);
  }
  if (!out) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
  }
  return out;
}

int decorate_func(pipe_ctx_t *ctx,
                  clux_context_t *exec1,
                  allocator_t *channel,
                  node_t *stmt,
                  bool in_func) {
  size_t count = stmt_func_node_get_decorator_count(stmt);
  if (count == 0) {
    return 0;
  }
  node_t *parent = node_get_parent(stmt);
  /* D6 方法面（T2）：class/struct 成员方法同通道物化。层序事实（T2.1
     实证）：typecheck（位 7）先于 method 全局化（位 11）——orig 留在
     类型体内则新体内部 `$decorated$` 裸名在 typecheck 期不可解析。
     按 D5「声明序先于壳体引用」收窄：方法面前插位上移到宿主类型声明
     所在语句序列（orig 以普通函数前插宿主 stmt 之前）；宿主壳与新体
     原位不动，classflat/method/classdown 零特判结论维持。 */
  bool is_method =
      parent && (node_get_kind(parent) == CLUX_NODE_CLASS_MEMBER ||
                 node_get_kind(parent) == CLUX_NODE_STRUCT_MEMBERS);
  node_t *container = parent;
  node_t *anchor = stmt;
  if (is_method) {
    /* 宿主上溯（≤4 跳：CLASS_MEMBER/STRUCT_MEMBERS → decl → 宿主
       stmt），越界防御 NULL 落回模块面找不到路径报错。 */
    node_t *host = NULL;
    size_t hops = 0;
    for (node_t *cur = stmt; cur && hops < 6;
         cur = node_get_parent(cur), hops++) {
      if (node_get_kind(cur) == CLUX_NODE_STMT_CLASS ||
          node_get_kind(cur) == CLUX_NODE_STMT_STRUCT) {
        host = cur;
        break;
      }
    }
    if (!host) {
      is_method = false;
    } else {
      container = node_get_parent(host);
      anchor = host;
    }
  }
  node_t *decl = stmt_func_node_get_func_decl(stmt);
  if (!decl) {
    return 0; /* 容错：无声明本体无可物化，维持透传 */
  }
  if (func_decl_node_get_generics(decl)) {
    node_t *name = func_decl_node_get_name(decl);
    clux_context_diag(ctx->engine,
                      CLUX_DIAG_ERROR,
                      node_get_location(name ? name : stmt),
                      "decorators on generic functions are not supported");
    return -1;
  }
  node_t *name_node = func_decl_node_get_name(decl);
  if (!name_node) {
    clux_context_diag(ctx->engine,
                      CLUX_DIAG_ERROR,
                      node_get_location(stmt),
                      "decorated function declaration requires a name");
    return -1;
  }
  char *fname = location_get(node_get_location(name_node), channel);
  if (!fname) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return -1;
  }
  /* T1.2 物化主通道：匿名求值源函数值（与运行期 exec_stmt_func 同链，
     不具名 declare）；失败链 decorate_var 同款（fwd_exec1_diag 先于
     真值判）。 */
  clux_value_t *value = exec_func_decl_value(exec1, decl);
  if (fwd_exec1_diag(ctx, exec1, stmt)) {
    allocator_free(channel, (void **)&fname);
    return -1;
  }
  if (is_real_error(value)) {
    value_diag(ctx, stmt, value);
    allocator_free(channel, (void **)&fname);
    return -1;
  }
  if (!value) {
    clux_context_diag(ctx->engine,
                      CLUX_DIAG_ERROR,
                      node_get_location(stmt),
                      "decorated function value evaluation failed");
    allocator_free(channel, (void **)&fname);
    return -1;
  }
  /* 逐装饰器物化轮（T0.3 源码序零改写：[[a]][[b]] ≡ a(b(f))，value
     逐轮演进）。标记值透传（wrapped == value 指针判等）跳过物化。 */
  for (size_t idx = 0; idx < count; idx++) {
    node_t *dec = stmt_func_node_get_decorator(stmt, idx);
    clux_value_t *wrapped =
        exec_apply_decorator(exec1, value, dec, node_get_location(stmt));
    if (fwd_exec1_diag(ctx, exec1, dec ? dec : stmt)) {
      allocator_free(channel, (void **)&fname);
      return -1;
    }
    if (is_real_error(wrapped)) {
      value_diag(ctx, dec ? dec : stmt, wrapped);
      allocator_free(channel, (void **)&fname);
      return -1;
    }
    if (!wrapped) {
      clux_context_diag(ctx->engine,
                        CLUX_DIAG_ERROR,
                        node_get_location(dec ? dec : stmt),
                        "decorator application failed");
      allocator_free(channel, (void **)&fname);
      return -1;
    }
    /* 透传判等取 clux_function_t 同一性：invoke 返回按值语义 memcpy 产新
       clux_value_t（return f 直返也换指针），值指针判等只覆盖类型标记
       （exec_apply_decorator 非 func 包装原指针直返）——函数真身同一
       才是"装饰器原样返回"的判据。指针比较无解引用，非 func 值安全。 */
    if (wrapped == value ||
        clux_func_get_function(wrapped) == clux_func_get_function(value)) {
      continue; /* 透传消费，无物化 */
    }
    /* T1.3 素材回溯：ast 槽必须是带体 EXPR_FUNC_DECL（exec-1 输入树
       借用），空体（前向声明态/cfunc）不可物化。 */
    node_t *w_ast = (node_t *)clux_func_get_ast(wrapped);
    node_t *w_body = (w_ast && node_get_kind(w_ast) == CLUX_NODE_EXPR_FUNC_DECL)
                         ? func_decl_node_get_body(w_ast)
                         : NULL;
    if (!w_body) {
      clux_context_diag(ctx->engine,
                        CLUX_DIAG_ERROR,
                        node_get_location(dec ? dec : stmt),
                        "decorator result of function '%s' must be a "
                        "function with a body",
                        fname);
      allocator_free(channel, (void **)&fname);
      return -1;
    }
    /* D5 双实体（前插位）：壳在插入容器的当前位（上轮前插后位移，
       逐轮重找）。容器面感知（D6）：模块级/局部面 = 父语句序列找 stmt；
       方法面 = 祖父 CLASS_MEMBERS 找 CLASS_MEMBER 包装壳（anchor）。 */
    size_t at = 0;
    bool found = false;
    if (container) {
      vec_t *siblings = node_get_children(container);
      for (size_t s = 0; s < vec_get_size(siblings); s++) {
        if ((node_t *)vec_get(siblings, s) == anchor) {
          at = s;
          found = true;
          break;
        }
      }
    }
    if (!found) {
      clux_context_diag(ctx->engine,
                        CLUX_DIAG_ERROR,
                        node_get_location(stmt),
                        "decorated function statement requires a parent "
                        "scope");
      allocator_free(channel, (void **)&fname);
      return -1;
    }
    char prefix[96];
    int written = snprintf(prefix, sizeof(prefix), "$decorated$%s", fname);
    char *orig_name = (written > 0 && (size_t)written < sizeof(prefix))
                          ? pass_synth_name(ctx, prefix)
                          : NULL;
    node_t *orig =
        orig_name ? solidify_clone_pending(channel, stmt, NULL, NULL) : NULL;
    if (!orig) {
      clux_context_diag(
          ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
      allocator_free(channel, (void **)&fname);
      return -1;
    }
    /* 原体剥装饰器：装饰器语义已收敛进物化链，orig 带残留装饰器会被
       sweep 再通道（嵌套装饰器属体内部，不受影响）。 */
    for (size_t d = 0; d < count; d++) {
      node_t *od = stmt_func_node_get_decorator(orig, d);
      delete_node(&od);
    }
    node_resize_children(orig, CLUX_STMT_FUNC_FIRST_DECORATOR);
    /* 标记打标须先于改名（orig 名取当前名叶源码名）+ 合成点产物自打
       （install 段 sweep 已过，desugar 同款协议）。 */
    node_t *orig_decl = stmt_func_node_get_func_decl(orig);
    node_t *orig_leaf =
        decorate_synth_ident(channel, orig_name, node_get_location(name_node));
    if (!orig_decl || !orig_leaf ||
        sema_marker_attach_orig_name(channel, orig_decl) != 0 ||
        sema_marker_mark_keep(channel, orig_decl) != 0) {
      delete_node(&orig);
      clux_context_diag(
          ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
      allocator_free(channel, (void **)&fname);
      return -1;
    }
    node_t *old_name = func_decl_node_get_name(orig_decl);
    func_decl_node_set_name(orig_decl, orig_leaf);
    delete_node(&old_name);
    /* 插入节点：orig 以普通函数前插（方法面前插位 = 宿主 stmt 之前，
       见入口注释；无壳——orig 是基建实体，仅新体捕获引用消费）。 */
    node_set_parent(orig, container);
    vec_insert(node_get_children(container), at, orig);
    /* 前插实体子树补扫（orig 位已被父循环游标越过）。 */
    if (decorate_sweep(ctx, exec1, channel, orig, in_func) != 0) {
      allocator_free(channel, (void **)&fname);
      return -1;
    }
    /* T1.4 捕获静态化 + 体克隆；壳保留体替换（D2）。 */
    node_t *new_body = decorate_func_clone_body(
        ctx, exec1, channel, wrapped, value, w_ast, w_body, orig_name, fname);
    if (!new_body) {
      allocator_free(channel, (void **)&fname);
      return -1;
    }
    node_t *old_body = func_decl_node_get_body(decl);
    func_decl_node_set_body(decl, new_body);
    delete_node(&old_body);
    value = wrapped;
  }
  /* 装饰器节点消费：逐个即删 + 槽位截断（decorate_var 同款）。 */
  for (size_t idx = 0; idx < count; idx++) {
    node_t *dec = stmt_func_node_get_decorator(stmt, idx);
    delete_node(&dec);
  }
  node_resize_children(stmt, CLUX_STMT_FUNC_FIRST_DECORATOR);
  allocator_free(channel, (void **)&fname);
  return 0;
}

/* comptime 通道全树清扫（步骤④ comptime 半部，T2.2 拆自单趟 sweep）：
   函数体内等嵌套位的 comptime if 剪枝 / comptime foreach 逐元素展开。
   顶层 comptime 已在段层安装循环解析，本通道只走嵌套位（exec-1 环境
   完整后统一求值，匹配旧 walk 全量收集时序）。语句位 comptime if 换
   选中臂块/整条摘除；comptime foreach 逐元素 body 块原位展开（兄弟
   语句位逐份拼接，不包块——旧 sema_expand_comptime_foreach_into 同
   形态）；展开体各份占语句位，idx 不动逐份复扫。
   返回 0 成功 / -1 失败（diag 已报）。 */
int comptime_sweep(pipe_ctx_t *ctx,
                   clux_context_t *exec1,
                   allocator_t *channel,
                   node_t *node) {
  if (!node) {
    return 0;
  }
  vec_t *children = node_get_children(node);
  size_t idx = 0;
  while (idx < vec_get_size(children)) {
    node_t *child = (node_t *)vec_get(children, idx);
    if (!child) {
      idx++;
      continue;
    }
    node_kind_t kind = node_get_kind(child);
    if (kind == CLUX_NODE_STMT_COMPTIME_IF) {
      node_t *arm = NULL;
      if (comptime_resolve_if(ctx, exec1, child, &arm) != 0) {
        return -1;
      }
      if (arm) {
        node_set_child(node, idx, arm); /* 换槽建父子关系，臂块占语句位 */
        delete_node(&child);            /* 未选臂随外壳销毁 */
        if (comptime_sweep(ctx, exec1, channel, arm) != 0) {
          return -1;
        }
      } else {
        node_t *removed = (node_t *)vec_erase(children, idx);
        delete_node(&removed);
        continue; /* 后续语句前移，idx 不动 */
      }
      continue;
    }
    if (kind == CLUX_NODE_STMT_COMPTIME_FOREACH) {
      vec_erase(children, idx); /* 先摘 foreach 本体再原位展开 */
      int failed = comptime_expand_foreach(ctx, channel, child, children, idx);
      delete_node(&child);
      if (failed != 0) {
        return -1;
      }
      continue; /* 展开体各份占语句位，idx 不动逐份处理 */
    }
    if (comptime_sweep(ctx, exec1, channel, child) != 0) {
      return -1;
    }
    idx++;
  }
  return 0;
}

/* ---- #keep/#name 标记内建拦截（US202612180001 v2 D1，T1.2） ---- */

/* 带装饰器变长尾的节点 → 尾区起始下标（FIRST_DECORATOR 协议）；
   无装饰器协议的 kind 返回 (size_t)-1。 */
static size_t decorator_tail_begin(int kind) {
  switch (kind) {
  case CLUX_NODE_STMT_FUNC:
    return CLUX_STMT_FUNC_FIRST_DECORATOR;
  case CLUX_NODE_STMT_VAR:
    return CLUX_STMT_VAR_FIRST_DECORATOR;
  case CLUX_NODE_STMT_TYPE:
    return CLUX_STMT_TYPE_FIRST_DECORATOR;
  case CLUX_NODE_STMT_STRUCT:
    return CLUX_STMT_STRUCT_FIRST_DECORATOR;
  case CLUX_NODE_STMT_ENUM:
    return CLUX_STMT_ENUM_FIRST_DECORATOR;
  case CLUX_NODE_STMT_UNION:
    return CLUX_STMT_UNION_FIRST_DECORATOR;
  case CLUX_NODE_STMT_BITFIELD:
    return CLUX_STMT_BITFIELD_FIRST_DECORATOR;
  case CLUX_NODE_STMT_INTERFACE:
    return CLUX_STMT_INTERFACE_FIRST_DECORATOR;
  case CLUX_NODE_STMT_CLASS:
    return CLUX_STMT_CLASS_FIRST_DECORATOR;
  case CLUX_NODE_FIELD:
    return CLUX_FIELD_FIRST_DECORATOR;
  default:
    return (size_t)-1;
  }
}

/* 识别标记内建装饰器：表达式为 EXPR_BUILTIN 且内建名 keep/name。
   返回 0=非标记 / 1=keep / 2=name。 */
static int marker_builtin_kind(node_t *decorator) {
  node_t *expr = decorator ? decorator_node_get_expr(decorator) : NULL;
  if (!expr || node_get_kind(expr) != CLUX_NODE_EXPR_BUILTIN) {
    return 0;
  }
  node_t *name = builtin_node_get_name(expr);
  if (!name) {
    return 0;
  }
  if (location_is(node_get_location(name), "keep")) {
    return 1;
  }
  if (location_is(node_get_location(name), "name")) {
    return 2;
  }
  return 0;
}

/* 扫描节点装饰器变长尾，consume 两标记内建（US202612180001 v2 D1）：
   装饰器求值应用前拦截（不进 exec-1 求值通道——两内建是编译期标记
   语法，非可求值函数）。STMT_FUNC 目标：keep → 原EXPR_BUILTIN节点搬入
   FUNC_DECL KEEP 槽（presence 即豁免位）；name → 唯一实参字符串字面量
   搬入 ORIG_NAME 槽。装饰器壳消费（vec_erase + delete：children 手工
   维护，先摘槽再删节点防二次释放）。非函数目标报英文 error（本轮仅
   函数面）。重复标记英文 error。返回 0 成功 / -1 失败（diag 已报）。 */
static int decorators_consume_markers(pipe_ctx_t *ctx, node_t *node) {
  size_t begin = decorator_tail_begin(node_get_kind(node));
  if (begin == (size_t)-1) {
    return 0;
  }
  vec_t *children = node_get_children(node);
  size_t idx = begin;
  while (idx < vec_get_size(children)) {
    node_t *dec = (node_t *)vec_get(children, idx);
    int marker = marker_builtin_kind(dec);
    if (!marker) {
      idx++;
      continue;
    }
    node_t *expr = decorator_node_get_expr(dec);
    const char *bname = marker == 1 ? "keep" : "name";
    if (node_get_kind(node) != CLUX_NODE_STMT_FUNC) {
      clux_context_diag(ctx->engine,
                        CLUX_DIAG_ERROR,
                        node_get_location(expr ? expr : dec),
                        "'#%s' marker applies to functions only",
                        bname);
      return -1;
    }
    node_t *decl = stmt_func_node_get_func_decl(node);
    if (!decl) {
      clux_context_diag(ctx->engine,
                        CLUX_DIAG_ERROR,
                        node_get_location(expr),
                        "'#%s' marker requires a function declaration",
                        bname);
      return -1;
    }
    if (marker == 1) {
      if (builtin_node_get_arg_count(expr) != 0) {
        clux_context_diag(ctx->engine,
                          CLUX_DIAG_ERROR,
                          node_get_location(expr),
                          "'#keep()' takes no arguments");
        return -1;
      }
      if (func_decl_node_get_annotation_keep(decl)) {
        clux_context_diag(ctx->engine,
                          CLUX_DIAG_ERROR,
                          node_get_location(expr),
                          "duplicate '#keep()' marker on the same function");
        return -1;
      }
      decorator_node_set_expr(dec, NULL); /* 摘槽防随壳 delete 二次释放 */
      func_decl_node_set_annotation_keep(decl, expr);
    } else {
      node_t *arg = builtin_node_get_arg_count(expr) == 1
                        ? builtin_node_get_arg(expr, 0)
                        : NULL;
      if (!arg || node_get_kind(arg) != CLUX_NODE_LITERAL_STRING) {
        clux_context_diag(
            ctx->engine,
            CLUX_DIAG_ERROR,
            node_get_location(expr),
            "'#name()' requires exactly one string literal argument");
        return -1;
      }
      if (func_decl_node_get_orig_name(decl)) {
        clux_context_diag(ctx->engine,
                          CLUX_DIAG_ERROR,
                          node_get_location(expr),
                          "duplicate '#name()' marker on the same function");
        return -1;
      }
      node_set_child(expr, CLUX_EXPR_BUILTIN_FIRST_ARG, NULL); /* 摘实参 */
      func_decl_node_set_orig_name(decl, arg);
      decorator_node_set_expr(dec, NULL);
      delete_node(&expr); /* 实参已搬入 ORIG_NAME，余壳销毁 */
    }
    vec_erase(children, idx); /* 壳消费：erase 后该位为下一装饰器，idx 不动 */
    delete_node(&dec);
  }
  return 0;
}

/* ---- orig 名自动附着 + pub/main keep 打标（US202612180001 v2 D3/D4，T1.3） ---- */

/* FUNC_DECL 附名 orig（D3 优先级 3——源码名；优先级 2 合成语义名沿
   同一通道：名叶文本即语义名，合成点与 install sweep 共用本服务）：
   ORIG_NAME 槽已占（用户 [[#name("x")]] 显式覆盖）时短路；无名叶（匿
   名函数表达式）无名可附跳过。合成 LITERAL_STRING 叶，location 借名叶
   区间（文本即名），标 synthetic（filename/位置仍面向用户，S4 '$' 名
   检查豁免协议同源）。T1.4 起跨文件共享（classhook/desugar/lifecycle/
   closure 合成点）——channel 由调用方提供（engine channel 或 pass
   arena facade 均可）。返回 0 成功 / -1 OOM。 */
int sema_marker_attach_orig_name(allocator_t *channel, node_t *decl) {
  if (!decl || func_decl_node_get_orig_name(decl)) {
    return 0;
  }
  node_t *name = func_decl_node_get_name(decl);
  if (!name) {
    return 0;
  }
  node_t *orig = create_literal_string_node(channel);
  if (!orig) {
    return -1;
  }
  location_t loc = *node_get_location(name);
  location_mark_synthetic(&loc);
  node_set_location(orig, &loc);
  func_decl_node_set_orig_name(decl, orig);
  return 0;
}

/* FUNC_DECL 打合成 keep 标记（D4 方案 A：keep = 豁免 = root，KEEP 槽
   presence 即位）：用户 [[#keep()]] 已落槽不动（同一语义不重复）。合成
   EXPR_BUILTIN 叶（不带实参——分析层只认 presence），location 借 decl
   首址标 synthetic。T1.4 起跨文件共享（合成点打标清单 D4 核对表）。
   返回 0 成功 / -1 OOM。 */
int sema_marker_mark_keep(allocator_t *channel, node_t *decl) {
  if (!decl || func_decl_node_get_annotation_keep(decl)) {
    return 0;
  }
  node_t *keep = create_builtin_node(channel);
  if (!keep) {
    return -1;
  }
  location_t loc = *node_get_location(decl);
  location_mark_synthetic(&loc);
  node_set_location(keep, &loc);
  func_decl_node_set_annotation_keep(decl, keep);
  return 0;
}

/* FUNC_DECL 打 reach 层 unused 标注（US202612180001 v2 D5 第 5 步，
   T3.1 cbe 消费）：UNUSED 槽 presence 即位，合成 EXPR_BUILTIN 叶
   （不带实参——cbe 渲染 attribute 只认 presence），location 借 decl
   首址标 synthetic。幂等（槽 presence 短路）。
   返回 0 成功 / -1 OOM。 */
int sema_marker_mark_unused(allocator_t *channel, node_t *decl) {
  if (!decl || func_decl_node_get_unused(decl)) {
    return 0;
  }
  node_t *marker = create_builtin_node(channel);
  if (!marker) {
    return -1;
  }
  location_t loc = *node_get_location(decl);
  location_mark_synthetic(&loc);
  node_set_location(marker, &loc);
  func_decl_node_set_unused(decl, marker);
  return 0;
}

/* main 入口协议函数判据（D4 表 #2，US202612170003 按名代理）：名叶源
   码名为 main。 */
static bool is_main_entry_func(node_t *decl) {
  node_t *name = decl ? func_decl_node_get_name(decl) : NULL;
  return name && location_is(node_get_location(name), "main");
}

/* 全树标记 sweep（install 收尾一趟）：① 每个 FUNC_DECL 附源码名 orig
   （D3 优先级 3——install 时机名叶仍是源码名，lift mangle 前附着），
   含顶层声明/嵌套函数表达式/class 成员方法；② pub class 成员函数打
   keep（D4 表 #1 面上的成员形态——pub = API 面）；合成点产物
   （classhook/defer/$copy$assign/closure）产生于 install 之后的层，
   其语义名与 keep 归 T1.4 各创建路径。幂等：两槽 presence 短路。
   返回 0 成功 / -1 OOM（diag 由调用方报）。 */
static int install_marker_sweep(pipe_ctx_t *ctx, node_t *node) {
  if (!node) {
    return 0;
  }
  allocator_t *channel = clux_context_get_allocator(ctx->engine);
  node_kind_t kind = node_get_kind(node);
  if (kind == CLUX_NODE_EXPR_FUNC_DECL &&
      sema_marker_attach_orig_name(channel, node) != 0) {
    return -1;
  }
  if (kind == CLUX_NODE_CLASS_MEMBER && class_member_node_get_pub(node)) {
    node_t *member = class_member_node_get_member(node);
    if (member && node_get_kind(member) == CLUX_NODE_STMT_FUNC &&
        sema_marker_mark_keep(channel, stmt_func_node_get_func_decl(member)) !=
            0) {
      return -1;
    }
  }
  vec_t *children = node_get_children(node);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    if (install_marker_sweep(ctx, (node_t *)vec_get(children, idx)) != 0) {
      return -1;
    }
  }
  return 0;
}

/* decorate 通道全树清扫（步骤④ 装饰器半部，T2.2 拆自单趟 sweep）：
   任意位置普通 var 装饰器材质化（func 值→value 槽改写调用链、标记
   值→透传、TDZ 无初值→静默消费；func/type 级声明装饰器本批不动树，
   切换批收编）。comptime var 跳过（恒顶层，comptime 层摘除步骤已消
   化）。与 comptime 通道作用对象不重叠：本通道只改 STMT_VAR 的
   VALUE 槽，树结构不动。
   返回 0 成功 / -1 失败（diag 已报）。 */
int decorate_sweep(pipe_ctx_t *ctx,
                   clux_context_t *exec1,
                   allocator_t *channel,
                   node_t *node,
                   bool in_func) {
  if (!node) {
    return 0;
  }
  if (decorators_consume_markers(ctx, node) != 0) {
    return -1;
  }
  /* 模块级判定位：STMT_FUNC（含 class 成员方法包装）与闭包体
     （EXPR_FUNC_DECL）之内即局部面，不折叠收窄。 */
  if (node_get_kind(node) == CLUX_NODE_STMT_VAR && !comptime_is_var(node) &&
      decorate_var(ctx, exec1, channel, node, !in_func) != 0) {
    return -1;
  }
  /* func 面双拦（T1.1）：STMT_FUNC 带装饰器走 decorate_func 物化通道
     （态 a 收编）；in_func 局部面不折叠收窄——与模块级同通道（T0.7）。 */
  if (node_get_kind(node) == CLUX_NODE_STMT_FUNC &&
      stmt_func_node_get_decorator_count(node) > 0 &&
      decorate_func(ctx, exec1, channel, node, in_func) != 0) {
    return -1;
  }
  vec_t *children = node_get_children(node);
  bool child_func = in_func || node_get_kind(node) == CLUX_NODE_STMT_FUNC ||
                    node_get_kind(node) == CLUX_NODE_EXPR_FUNC_DECL;
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    node_t *child = (node_t *)vec_get(children, idx);
    if (decorate_sweep(ctx, exec1, channel, child, child_func) != 0) {
      return -1;
    }
  }
  return 0;
}

/* ---- 值 → 字面量渲染（与已删的 render.c 常量渲染同算法） ---- */

/* 整数按 kind 宽度读取：引擎按自然宽度 memcpy 存储，i8 负值须按窄宽
   读出再符号扩展（memcpy 进 int64 高位补零会把 -128 读成 128）。 */
static int
solidify_render_int(clux_type_t *type, void *raw, char *buf, size_t cap) {
  long long sval = 0;
  unsigned long long uval = 0;
  int is_signed = 1;
  switch (clux_type_get_kind(type)) {
  case CLUX_TYPE_I8:
    sval = *(int8_t *)raw;
    break;
  case CLUX_TYPE_I16:
    sval = *(int16_t *)raw;
    break;
  case CLUX_TYPE_I32:
    sval = *(int32_t *)raw;
    break;
  case CLUX_TYPE_I64:
    sval = *(int64_t *)raw;
    break;
  case CLUX_TYPE_ISIZE:
    sval = (long long)*(intptr_t *)raw;
    break;
  case CLUX_TYPE_U8:
    uval = *(uint8_t *)raw;
    is_signed = 0;
    break;
  case CLUX_TYPE_U16:
    uval = *(uint16_t *)raw;
    is_signed = 0;
    break;
  case CLUX_TYPE_U32:
    uval = *(uint32_t *)raw;
    is_signed = 0;
    break;
  case CLUX_TYPE_U64:
    uval = *(uint64_t *)raw;
    is_signed = 0;
    break;
  case CLUX_TYPE_USIZE:
    uval = (unsigned long long)*(size_t *)raw;
    is_signed = 0;
    break;
  default:
    return 0;
  }
  const char *suffix = clux_type_get_name(type);
  if (!suffix) {
    suffix = "i32";
  }
  int len = is_signed ? snprintf(buf, cap, "%lld%s", sval, suffix)
                      : snprintf(buf, cap, "%llu%s", uval, suffix);
  return len > 0 && (size_t)len < cap;
}

/* 树上 loc 借用文本的分配通道（pass_synth_name 同款协议）：文本被
   固化树 loc 跨 pass 借用，pass arena 在链交替中被销毁 → 须投
   mount_arena 存活至输出期消解；ctx->sema 缺席时兜底本 pass arena。 */
static pass_arena_t *text_arena(pipe_ctx_t *ctx) {
  return (ctx->sema && ctx->sema->mount_arena) ? ctx->sema->mount_arena
                                               : ctx->arena;
}

/* 字符串渲染：带引号 + 常见转义（\" \\ \n \t \r）；其余控制字符
   渲染失败（语法层转义域保守对齐）；UTF-8 字节原样保留。先数长度
   再填充，文本投 mount_arena（进树终态，跨 pass 借用）。 */
static char *solidify_render_str_text(pipe_ctx_t *ctx, const char *str) {
  size_t extra = 0;
  for (const char *p = str; *p; p++) {
    unsigned char c = (unsigned char)*p;
    if (c == '"' || c == '\\' || c == '\n' || c == '\t' || c == '\r') {
      extra += 2;
    } else if (c < 0x20 || c == 0x7f) {
      return NULL;
    } else {
      extra += 1;
    }
  }
  if (extra + 3 < extra) {
    return NULL;
  }
  char *out = pass_arena_alloc(text_arena(ctx), extra + 3);
  if (!out) {
    return NULL;
  }
  size_t pos = 0;
  out[pos++] = '"';
  for (const char *p = str; *p; p++) {
    char c = *p;
    if (c == '"' || c == '\\') {
      out[pos++] = '\\';
      out[pos++] = c;
    } else if (c == '\n') {
      out[pos++] = '\\';
      out[pos++] = 'n';
    } else if (c == '\t') {
      out[pos++] = '\\';
      out[pos++] = 't';
    } else if (c == '\r') {
      out[pos++] = '\\';
      out[pos++] = 'r';
    } else {
      out[pos++] = c;
    }
  }
  out[pos++] = '"';
  out[pos] = '\0';
  return out;
}

/* 值 → 字面量节点（经 arena 门面分配）：I8..USIZE/F32/F64/BOOL/
   STR 可字面量化，其余（struct 构造值/func 值等）返回 NULL 交调用
   方报错。loc = 引用点 loc 浅拷 + begin/end.offset 改指 arena 文本
   + synthetic 标记（unparse 按区间原文输出，roundtrip 天然成立；
   check 的 '$' 名字检查对合成标记豁免）。 */
static node_t *solidify_render_literal(pipe_ctx_t *ctx,
                                       allocator_t *facade,
                                       clux_value_t *value,
                                       const location_t *ref) {
  clux_type_t *type = clux_value_get_type(value);
  clux_type_kind_t kind = clux_type_get_kind(type);
  void *raw = clux_value_get_raw(value, 0);
  if (!raw) {
    return NULL;
  }
  char buf[64];
  node_kind_t node_kind = CLUX_NODE_LITERAL_NUMERIC;
  const char *text = buf;
  char *owned = NULL;
  size_t text_len;
  switch (kind) {
  case CLUX_TYPE_I8:
  case CLUX_TYPE_I16:
  case CLUX_TYPE_I32:
  case CLUX_TYPE_I64:
  case CLUX_TYPE_ISIZE:
  case CLUX_TYPE_U8:
  case CLUX_TYPE_U16:
  case CLUX_TYPE_U32:
  case CLUX_TYPE_U64:
  case CLUX_TYPE_USIZE:
    if (!solidify_render_int(type, raw, buf, sizeof(buf))) {
      return NULL;
    }
    break;
  case CLUX_TYPE_F32:
  case CLUX_TYPE_F64: {
    double num = kind == CLUX_TYPE_F32 ? (double)*(float *)raw : *(double *)raw;
    const char *suffix = clux_type_get_name(type);
    if (!suffix) {
      suffix = "f32";
    }
    int len = snprintf(buf, sizeof(buf), "%.17g", num);
    bool needs_dot =
        len > 0 && !strchr(buf, '.') && !strchr(buf, 'e') && !strchr(buf, 'E');
    if (len <= 0 ||
        (size_t)len + (needs_dot ? 2 : 0) + strlen(suffix) >= sizeof(buf)) {
      return NULL;
    }
    if (needs_dot) {
      buf[len] = '.';
      buf[len + 1] = '\0';
    }
    strcat(buf, suffix);
    break;
  }
  case CLUX_TYPE_BOOL:
    node_kind = CLUX_NODE_LITERAL_BOOLEAN;
    text = *(bool *)raw ? "true" : "false";
    break;
  case CLUX_TYPE_STR: {
    node_kind = CLUX_NODE_LITERAL_STRING;
    owned = solidify_render_str_text(ctx, *(char **)raw);
    if (!owned) {
      return NULL;
    }
    text = owned;
    break;
  }
  default:
    return NULL; /* 不可字面量化（struct 构造/func 值等） */
  }
  text_len = strlen(text);
  /* 确保区间文本落在 mount_arena：buf 栈文本复制一份（owned 已在
     mount_arena）；树上 loc 跨 pass 借用，pass arena 链交替即销毁。 */
  if (!owned) {
    owned = pass_arena_alloc(text_arena(ctx), text_len + 1);
    if (!owned) {
      return NULL;
    }
    memcpy(owned, text, text_len + 1);
  }
  node_t *node = create_node(facade, node_kind);
  if (!node) {
    return NULL;
  }
  location_t loc = *ref;
  loc.begin.offset = owned;
  loc.end.offset = owned + text_len;
  location_mark_synthetic(&loc);
  node_set_location(node, &loc);
  return node;
}

/* ---- 步骤⑥：纯深克隆（零变换，分配通道经 arena 门面） ---- */

/* 深克隆（挂起替换态，§2.6 展开机制）：命中迭代变量名字的
   LITERAL_IDENTIFIER 替换为元素源子树克隆（文本匹配无遮蔽分析）；
   元素克隆期间解除挂起防自引用（旧 subst 挂起/恢复协议）。
   subst_name 为 NULL 即纯克隆。分配通道由调用方决定：步骤⑥ 传
   arena 门面（固化树），T3 展开通道传工作树 channel（中间产物，
   随步骤⑥二次克隆后由工作树销毁回收）。 */
static node_t *solidify_clone_pending(allocator_t *allocator,
                                      node_t *src,
                                      const char *subst_name,
                                      node_t *subst_src) {
  if (!src) {
    return NULL;
  }
  if (subst_name && node_get_kind(src) == CLUX_NODE_LITERAL_IDENTIFIER) {
    char *text = location_get(node_get_location(src), allocator);
    if (text) {
      int match = strcmp(text, subst_name) == 0;
      allocator_free(allocator, (void **)&text);
      if (match) {
        return solidify_clone_pending(allocator, subst_src, NULL, NULL);
      }
    }
  }
  node_t *out = create_node(allocator, node_get_kind(src));
  if (!out) {
    return NULL;
  }
  node_set_location(out, node_get_location(src));
  vec_t *children = node_get_children(src);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    if (!vec_get(children, idx)) {
      node_add_child(out, NULL); /* NULL 槽保留下标（同 clone.c 协议） */
      continue;
    }
    node_t *child = solidify_clone_pending(
        allocator, (node_t *)vec_get(children, idx), subst_name, subst_src);
    if (!child) {
      return NULL; /* 半成品归 arena destroy/工作树销毁，调用方按失败处理 */
    }
    node_add_child(out, child);
  }
  return out;
}

node_t *solidify_clone_tree(allocator_t *facade, node_t *src) {
  return solidify_clone_pending(facade, src, NULL, NULL);
}

/* ---- 步骤②b：泛型单态化 + 不动点循环（T4，delta-design §2.3） ----
   共享类型/宏（generic_def_t/generic_instance_t/generic_site_t/generic_env_t、
   GENERIC_MAX_INSTANCES/GENERIC_INFER_MAX_PARAMS）已升格 sema_internal.h（T2.2
   拆层：install/instantiate 段层与 comptime 层 prologue 交叉消费）。 ---- */

static char *dup_text(allocator_t *channel, const char *text) {
  size_t len = strlen(text);
  char *out = allocator_alloc(channel, len + 1);
  if (out) {
    memcpy(out, text, len + 1);
  }
  return out;
}

/* 实例名/合成名字叶（进树终态）：文本投 sema mount_arena（树上 loc
   offset 是文本指针，pass arena 在链交替中被销毁，挂载文本须跨 pass
   存活至输出期；ctx->sema 缺席时兜底本 pass arena，永不 free）；loc
   借 ref 的 line/col/filename + offset 指向 arena 文本 + synthetic
   标记（unparse 按区间原文输出 roundtrip 成立，check '$' 检查豁免，
   对齐 render_literal 先例）。节点本体走调用方通道。 */
node_t *sema_ident_leaf(pipe_ctx_t *ctx,
                        allocator_t *channel,
                        const char *text,
                        const location_t *ref) {
  size_t len = strlen(text);
  pass_arena_t *text_arena = (ctx->sema && ctx->sema->mount_arena)
                                 ? ctx->sema->mount_arena
                                 : ctx->arena;
  char *owned = pass_arena_alloc(text_arena, len + 1);
  node_t *node =
      owned ? create_node(channel, CLUX_NODE_LITERAL_IDENTIFIER) : NULL;
  if (!owned || !node) {
    if (node) {
      delete_node(&node);
    }
    return NULL;
  }
  memcpy(owned, text, len + 1);
  location_t loc = *ref;
  loc.begin.offset = owned;
  loc.end.offset = owned + len;
  location_mark_synthetic(&loc);
  node_set_location(node, &loc);
  return node;
}

/* 语句 → 泛型参数表节点（TYPE/FUNC/STRUCT/UNION/INTERFACE 五 kind，
   旧 sema_stmt_generics_node 同分派）。 */
static node_t *stmt_generics_node(node_t *stmt) {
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
node_t *sema_stmt_name_node(node_t *stmt) {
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
static int generic_stmt_is_def(node_t *stmt) {
  node_t *generics = stmt_generics_node(stmt);
  return generics && vec_get_size(node_get_children(generics)) > 0;
}

/* 泛型形参名字文本：GENERIC_PARAM 取 NAME 槽；尾部 rest（...Args）
   取操作数名。无名/非名字形态返回 NULL（不参与代换）。 */
static char *generic_param_name(allocator_t *channel, node_t *param) {
  node_t *name = NULL;
  if (node_get_kind(param) == CLUX_NODE_GENERIC_PARAM) {
    name = generic_param_node_get_name(param);
  } else if (node_get_kind(param) == CLUX_NODE_EXPR_REST) {
    name = rest_node_get_expr(param);
  }
  return sema_is_name_form(name)
             ? location_get(node_get_location(name), channel)
             : NULL;
}

/* 拼名文本段：名字形态取源文本（省略槽与显式同文本折叠为同一实例
   名），复合形态记 '?'。 */
static void
append_arg_name(string_t *joined, allocator_t *channel, node_t *node) {
  string_append_cstr(joined, "$");
  char *text = sema_is_name_form(node)
                   ? location_get(node_get_location(node), channel)
                   : NULL;
  if (text) {
    string_append_cstr(joined, text);
    allocator_free(channel, (void **)&text);
  } else {
    string_append_cstr(joined, "?");
  }
}

static generic_def_t *generic_def_find(generic_env_t *env, const char *name) {
  for (size_t idx = 0; idx < vec_get_size(env->defs); idx++) {
    generic_def_t *def = (generic_def_t *)vec_get(env->defs, idx);
    if (def->name && strcmp(def->name, name) == 0) {
      return def;
    }
  }
  return NULL;
}

static generic_def_t *generic_def_find_by_stmt(generic_env_t *env,
                                               node_t *stmt) {
  for (size_t idx = 0; idx < vec_get_size(env->defs); idx++) {
    generic_def_t *def = (generic_def_t *)vec_get(env->defs, idx);
    if (def->stmt == stmt) {
      return def;
    }
  }
  return NULL;
}

static generic_instance_t *generic_instance_find(generic_env_t *env,
                                                 const char *name) {
  for (size_t idx = 0; idx < vec_get_size(env->instances); idx++) {
    generic_instance_t *inst =
        (generic_instance_t *)vec_get(env->instances, idx);
    if (inst->name && strcmp(inst->name, name) == 0) {
      return inst;
    }
  }
  return NULL;
}

static generic_site_t *generic_site_find(generic_env_t *env, node_t *node) {
  for (size_t idx = 0; idx < vec_get_size(env->sites); idx++) {
    generic_site_t *site = (generic_site_t *)vec_get(env->sites, idx);
    if (site->node == node) {
      return site;
    }
  }
  return NULL;
}

/* site 登记（node 指针判重幂等，跨轮重收集安全）。
   返回 0 成功 / -1 OOM。 */
static int generic_site_push(generic_env_t *env,
                             node_t *node,
                             generic_instance_t *inst,
                             int is_call) {
  if (generic_site_find(env, node)) {
    return 0;
  }
  generic_site_t *site = allocator_alloc(env->channel, sizeof(generic_site_t));
  if (!site) {
    return -1;
  }
  site->node = node;
  site->inst = inst;
  site->is_call = is_call;
  vec_push(env->sites, site);
  return 0;
}

/* 实例条目销毁：name 归 pass arena 永不释放；param_names 逐 free；
   owned_args 置位时 args 递删（借用形态全不删）。 */
static void generic_instance_destroy(generic_env_t *env,
                                     generic_instance_t *inst) {
  if (!inst) {
    return;
  }
  if (inst->param_names) {
    for (size_t idx = 0; idx < vec_get_size(inst->param_names); idx++) {
      char *name = (char *)vec_get(inst->param_names, idx);
      if (name) {
        allocator_free(env->channel, (void **)&name);
      }
    }
    delete_vec(&inst->param_names);
  }
  if (inst->args) {
    if (inst->owned_args) {
      for (size_t idx = 0; idx < vec_get_size(inst->args); idx++) {
        node_t *arg = (node_t *)vec_get(inst->args, idx);
        delete_node(&arg);
      }
    } else if (inst->owned_pack) {
      /* 下标形态：args 全借用原树，唯包段 TUPLE 是复制新叶（owned）。 */
      delete_node(&inst->owned_pack);
    }
    delete_vec(&inst->args);
  }
  allocator_free(env->channel, (void **)&inst);
}

void generic_env_destroy(generic_env_t *env) {
  if (!env) {
    return;
  }
  if (env->instances) {
    for (size_t idx = 0; idx < vec_get_size(env->instances); idx++) {
      generic_instance_destroy(
          env, (generic_instance_t *)vec_get(env->instances, idx));
    }
    delete_vec(&env->instances);
  }
  if (env->sites) {
    for (size_t idx = 0; idx < vec_get_size(env->sites); idx++) {
      generic_site_t *site = (generic_site_t *)vec_get(env->sites, idx);
      allocator_free(env->channel, (void **)&site);
    }
    delete_vec(&env->sites);
  }
  if (env->defs) {
    for (size_t idx = 0; idx < vec_get_size(env->defs); idx++) {
      generic_def_t *def = (generic_def_t *)vec_get(env->defs, idx);
      if (def->name) {
        allocator_free(env->channel, (void **)&def->name);
      }
      allocator_free(env->channel, (void **)&def);
    }
    delete_vec(&env->defs);
  }
}

static int generic_env_init(generic_env_t *env,
                            pipe_ctx_t *ctx,
                            clux_context_t *exec1,
                            allocator_t *channel) {
  memset(env, 0, sizeof(*env));
  env->ctx = ctx;
  env->exec1 = exec1;
  env->channel = channel;
  env->defs = create_vec(channel);
  env->instances = create_vec(channel);
  env->sites = create_vec(channel);
  if (!env->defs || !env->instances || !env->sites) {
    generic_env_destroy(env);
    return -1;
  }
  return 0;
}

/* 顶层泛型定义收集（按名去重，幂等——不动点每轮全量重跑）。
   返回 0 成功 / -1 OOM。 */
static int generic_def_collect(generic_env_t *env, node_t *stmt) {
  node_t *generics = stmt_generics_node(stmt);
  node_t *name_node = sema_stmt_name_node(stmt);
  if (!generics || vec_get_size(node_get_children(generics)) == 0 ||
      !sema_is_name_form(name_node)) {
    return 0;
  }
  char *name = location_get(node_get_location(name_node), env->channel);
  if (!name) {
    return -1;
  }
  if (generic_def_find(env, name)) {
    allocator_free(env->channel, (void **)&name);
    return 0;
  }
  generic_def_t *def = allocator_alloc(env->channel, sizeof(generic_def_t));
  if (!def) {
    allocator_free(env->channel, (void **)&name);
    return -1;
  }
  def->name = name;
  def->stmt = stmt;
  def->consumed = 0;
  vec_push(env->defs, def);
  return 0;
}

/* 下标显实参使用点登记：拼实例名 base$arg1$...（省略槽并入 DEFAULT
   默认值文本——与显式同文本折叠同一实例；尾部 EXPR_REST 参数包吸收
   剩余实参逐个拼接，TUPLE 聚合挂 args 尾）→ 按名查重（同组合二次
   命中仅补 site）→ 首登建实例条目（args=树上借用，owned_args=0）。
   对齐校验违约（无包超数 / 缺参无默认）= 用户错误，diag 后返回 -1
   （语义期 fail-fast）。use 已由调用方验证 base+实参全名字形态。
   返回 0 成功 / -1 失败（diag 已报）。 */
static int generic_instant_register(generic_env_t *env,
                                    node_t *use,
                                    const char *base_name) {
  pipe_ctx_t *ctx = env->ctx;
  generic_def_t *def = generic_def_find(env, base_name);
  if (!def) {
    return 0; /* 防御：收集时已验证泛型名 */
  }
  node_t *generics = stmt_generics_node(def->stmt);
  vec_t *params = generics ? node_get_children(generics) : NULL;
  size_t param_count = params ? vec_get_size(params) : 0;
  /* 尾部 rest = 参数包：吸收剩余实参（§6.4）。 */
  size_t pack_pos = (size_t)-1;
  if (param_count && node_get_kind((node_t *)vec_get(
                         params, param_count - 1)) == CLUX_NODE_EXPR_REST) {
    pack_pos = param_count - 1;
  }
  size_t positional = pack_pos != (size_t)-1 ? pack_pos : param_count;
  vec_t *children = node_get_children(use);
  /* 批 22 协议：SUBSCRIPT children = [BASE, TYPE, arg...]，实参自
     FIRST_ARG 起（TYPE 槽语义期恒 NULL，mount 才回填）。 */
  size_t arg_count = vec_get_size(children) - CLUX_EXPR_SUBSCRIPT_FIRST_ARG;
  if (arg_count > positional && pack_pos == (size_t)-1) {
    clux_context_diag(ctx->engine,
                      CLUX_DIAG_ERROR,
                      node_get_location(use),
                      "generic '%s' expects %zu type arguments, got %zu",
                      base_name,
                      param_count,
                      arg_count);
    return -1;
  }
  if (arg_count < positional) {
    /* 缺参逐尾部查 DEFAULT 槽（默认值从右向左省略，§6.2）。 */
    for (size_t idx = arg_count; idx < positional; idx++) {
      node_t *param = (node_t *)vec_get(params, idx);
      if (node_get_kind(param) != CLUX_NODE_GENERIC_PARAM ||
          !generic_param_node_get_default(param)) {
        char *pname = generic_param_name(env->channel, param);
        clux_context_diag(ctx->engine,
                          CLUX_DIAG_ERROR,
                          node_get_location(use),
                          "missing generic argument '%s'",
                          pname ? pname : base_name);
        if (pname) {
          allocator_free(env->channel, (void **)&pname);
        }
        return -1;
      }
    }
  }
  /* 拼名：positional 段（显式实参 / 省略槽默认值文本）+ 包段。 */
  string_t *joined = create_string(env->channel);
  if (!joined) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return -1;
  }
  string_append_cstr(joined, base_name);
  for (size_t idx = 0; idx < positional; idx++) {
    node_t *arg =
        idx < arg_count
            ? (node_t *)vec_get(children, CLUX_EXPR_SUBSCRIPT_FIRST_ARG + idx)
            : generic_param_node_get_default((node_t *)vec_get(params, idx));
    append_arg_name(joined, env->channel, arg);
  }
  for (size_t idx = positional; idx < arg_count; idx++) {
    append_arg_name(
        joined,
        env->channel,
        (node_t *)vec_get(children, CLUX_EXPR_SUBSCRIPT_FIRST_ARG + idx));
  }
  generic_instance_t *inst =
      generic_instance_find(env, string_get_data(joined));
  if (!inst) {
    inst = allocator_alloc(env->channel, sizeof(generic_instance_t));
    if (inst) {
      memset(inst, 0, sizeof(*inst));
      size_t len = string_get_size(joined);
      /* 实例名被物化定义名叶 loc 直接借用（inst_clone 改名）且
         fold 出口复制进树上叶子：投 mount_arena 跨 pass 存活。 */
      inst->name = pass_arena_alloc(text_arena(ctx), len + 1);
    }
    if (inst && inst->name) {
      memcpy(inst->name, string_get_data(joined), string_get_size(joined) + 1);
      inst->def = def;
      inst->param_names = create_vec(env->channel);
      inst->args = create_vec(env->channel);
      inst->owned_args = 0;
      inst->materialized = 0;
    }
    if (inst && inst->name && inst->param_names && inst->args) {
      for (size_t idx = 0; idx < positional; idx++) {
        node_t *param = (node_t *)vec_get(params, idx);
        vec_push(inst->param_names, generic_param_name(env->channel, param));
        vec_push(inst->args,
                 idx < arg_count
                     ? (node_t *)vec_get(children,
                                         CLUX_EXPR_SUBSCRIPT_FIRST_ARG + idx)
                     : generic_param_node_get_default(param));
      }
      if (pack_pos != (size_t)-1) {
        vec_push(inst->param_names,
                 generic_param_name(env->channel,
                                    (node_t *)vec_get(params, pack_pos)));
        node_t *pack = create_tuple_node(env->channel);
        if (pack) {
          for (size_t idx = positional; idx < arg_count; idx++) {
            /* 实参收口为名字形态叶子（收集期已验证）：按 kind+location
               复制新叶挂入 TUPLE——delete_node 递归释放子节点，不可借
               原树（旧 sema_instant_register 同协议）。 */
            node_t *arg = (node_t *)vec_get(
                children, CLUX_EXPR_SUBSCRIPT_FIRST_ARG + idx);
            node_t *elem = create_node(env->channel, node_get_kind(arg));
            if (elem) {
              node_set_location(elem, node_get_location(arg));
              tuple_node_add_elem(pack, elem);
            }
          }
          vec_push(inst->args, pack);
          inst->owned_pack = pack;
        } else {
          vec_push(inst->args, NULL); /* 占位对齐（OOM 路径统一失败） */
        }
      }
      def->consumed = 1;
      vec_push(env->instances, inst);
    } else {
      generic_instance_destroy(env, inst);
      inst = NULL;
    }
  }
  delete_string(&joined);
  if (!inst || generic_site_push(env, use, inst, 0) != 0) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return -1;
  }
  return 0;
}

/* T2.2：跨模块下标使用点登记（mod::Base[args]，调用方已验证 base 为
   模块限定二元且目标模块存在）。实参全名字形态 → append_arg_name 协议
   拼实例名（与定义方 generic_instant_register 同构）。目标 exports 命中
   → 建 cross 轻量实例（def/args 恒空——物化体归定义方，materialized
   置位防尾插）+ site（fold 换 mod::InstName 形态）；未命中 → 按模块+名
   查重登记 cross_requests（sema 持有，归 sema_destroy 释放）交编排器
   路由，SUBSCRIPT 原样存活（定义方扩 exports 后复跑命中）。
   返回 0 成功/跳过 / -1 失败（OOM diag 已报）。 */
static int collect_cross_subscript(generic_env_t *env,
                                   node_t *use,
                                   node_t *sub_base,
                                   clux_module_t *module,
                                   const char *module_name) {
  pipe_ctx_t *ctx = env->ctx;
  vec_t *children = node_get_children(use);
  size_t count = vec_get_size(children);
  size_t idx = CLUX_EXPR_SUBSCRIPT_FIRST_ARG;
  for (; idx < count; idx++) {
    if (!sema_is_name_form((node_t *)vec_get(children, idx))) {
      return 0; /* 复合实参：不登记，运行期实例化兜底（同本地语义） */
    }
  }
  node_t *right = binary_node_get_right(sub_base);
  string_t *joined = create_string(env->channel);
  char *base_text =
      joined ? location_get(node_get_location(right), env->channel) : NULL;
  if (!joined || !base_text) {
    if (base_text) {
      allocator_free(env->channel, (void **)&base_text);
    }
    delete_string(&joined);
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return -1;
  }
  string_append_cstr(joined, base_text);
  allocator_free(env->channel, (void **)&base_text);
  for (size_t a = CLUX_EXPR_SUBSCRIPT_FIRST_ARG; a < count; a++) {
    append_arg_name(joined, env->channel, (node_t *)vec_get(children, a));
  }
  generic_instance_t *inst =
      generic_instance_find(env, string_get_data(joined));
  if (!inst) {
    /* 模块未注册（module==NULL）：永不命中导出面，直接走请求登记，
       由编排器路由轮报 unknown module。 */
    vec_t *exports = module ? clux_module_get_exports(module) : NULL;
    int exported = 0;
    for (size_t e = 0; exports && e < vec_get_size(exports); e++) {
      const char *name = (const char *)vec_get(exports, e);
      if (name && strcmp(name, string_get_data(joined)) == 0) {
        exported = 1;
        break;
      }
    }
    if (exported) {
      inst = allocator_alloc(env->channel, sizeof(generic_instance_t));
      size_t len = string_get_size(joined);
      char *iname = inst ? pass_arena_alloc(text_arena(ctx), len + 1) : NULL;
      if (inst && iname) {
        memset(inst, 0, sizeof(*inst));
        memcpy(iname, string_get_data(joined), len + 1);
        inst->name = iname;
        inst->cross = 1;        /* fold 换 mod::InstName 形态 */
        inst->materialized = 1; /* 物化体归定义方，本方永不尾插 */
        vec_push(env->instances, inst);
      } else {
        if (inst) {
          allocator_free(env->channel, (void **)&inst);
        }
        inst = NULL;
      }
    } else {
      /* 未命中：登记 cross_request 交编排器路由（按模块+实例名查重，
         同组合二次使用点不重复登记；双字符串 independent 拷贝 +
         location 值快照，loc 指针归树/位置表稳定）。 */
      clux_sema_t *sema = ctx->sema;
      if (sema) {
        int queued = 0;
        for (size_t r = 0; r < vec_get_size(sema->cross_requests); r++) {
          sema_cross_request_t *req =
              (sema_cross_request_t *)vec_get(sema->cross_requests, r);
          if (strcmp(req->module_name, module_name) == 0 &&
              strcmp(req->inst_name, string_get_data(joined)) == 0) {
            queued = 1;
            break;
          }
        }
        if (!queued) {
          allocator_t *channel = clux_context_get_allocator(ctx->engine);
          sema_cross_request_t *req =
              allocator_alloc(channel, sizeof(sema_cross_request_t));
          size_t mlen = strlen(module_name) + 1;
          size_t ilen = string_get_size(joined) + 1;
          char *mname = req ? allocator_alloc(channel, mlen) : NULL;
          char *iname = req ? allocator_alloc(channel, ilen) : NULL;
          if (!req || !mname || !iname) {
            if (mname) {
              allocator_free(channel, (void **)&mname);
            }
            if (iname) {
              allocator_free(channel, (void **)&iname);
            }
            if (req) {
              allocator_free(channel, (void **)&req);
            }
            delete_string(&joined);
            clux_context_diag(
                ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
            return -1;
          }
          memcpy(mname, module_name, mlen);
          memcpy(iname, string_get_data(joined), ilen);
          req->module_name = mname;
          req->inst_name = iname;
          const location_t *loc = node_get_location(use);
          location_t zero_loc = {0};
          req->loc = loc ? *loc : zero_loc;
          vec_push(sema->cross_requests, req);
        }
      }
      /* 无 cross 实例：本轮不建 site，SUBSCRIPT 原样存活。 */
      inst = NULL;
    }
  }
  int failed = 0;
  if (inst && generic_site_push(env, use, inst, 0) != 0) {
    failed = -1;
  }
  delete_string(&joined);
  if (failed != 0) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
  }
  return failed;
}

/* T2.2：编排器种子消费（定义方 instantiate 层入口调用，本地使用点收集
   之前）。种子串 = 实例名整体（'$' 连接：首段模板名、余段实参文本，与
   generic_instant_register 拼名同构——缺省槽填默认值文本的形态由种子
   生产侧保证不出现）。不走 generic_instant_register——其 args 借用树上
   叶（owned_args=0），种子无树可借会悬空；手工建 owned 实例（实参
   sema_ident_leaf 合成名字叶 + zero loc，owned_args=1 建参前置位，对齐
   generic_infer_call 先例）。跨模块不支持默认值与参数包：严格 arity
   校验；无本地定义/数量不符报英文错误。逐条消费即释放（vec_erase 取出
   后 free），失败时剩余种子由 sema_destroy 兜底。返回 0 成功 / -1 失败
   （diag 已报）。 */
static int consume_seed_instances(generic_env_t *env) {
  pipe_ctx_t *ctx = env->ctx;
  clux_sema_t *sema = ctx->sema;
  if (!sema) {
    return 0;
  }
  allocator_t *channel = clux_context_get_allocator(ctx->engine);
  location_t zero_loc = {0};
  while (vec_get_size(sema->seed_instances) > 0) {
    char *seed = (char *)vec_erase(sema->seed_instances, 0);
    if (!seed) {
      continue;
    }
    const char *dollar = strchr(seed, '$');
    if (!dollar) {
      clux_context_diag(ctx->engine,
                        CLUX_DIAG_ERROR,
                        NULL,
                        "malformed cross-module generic seed '%s'",
                        seed);
      allocator_free(channel, (void **)&seed);
      return -1;
    }
    size_t base_len = (size_t)(dollar - seed);
    char *base_name = allocator_alloc(env->channel, base_len + 1);
    if (!base_name) {
      clux_context_diag(
          ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
      allocator_free(channel, (void **)&seed);
      return -1;
    }
    memcpy(base_name, seed, base_len);
    base_name[base_len] = '\0';
    generic_def_t *def = generic_def_find(env, base_name);
    if (!def) {
      clux_context_diag(ctx->engine,
                        CLUX_DIAG_ERROR,
                        NULL,
                        "cross-module generic template '%s' not found",
                        base_name);
      allocator_free(env->channel, (void **)&base_name);
      allocator_free(channel, (void **)&seed);
      return -1;
    }
    allocator_free(env->channel, (void **)&base_name);
    /* 严格 arity：跨模块不支持参数包与默认值（无树可借、默认值文本
       无法重放），实参数必须与形参数严格相等。 */
    node_t *generics = stmt_generics_node(def->stmt);
    vec_t *params = generics ? node_get_children(generics) : NULL;
    size_t param_count = params ? vec_get_size(params) : 0;
    if (param_count && node_get_kind((node_t *)vec_get(
                           params, param_count - 1)) == CLUX_NODE_EXPR_REST) {
      clux_context_diag(ctx->engine,
                        CLUX_DIAG_ERROR,
                        NULL,
                        "generic parameter packs are not supported across "
                        "modules");
      allocator_free(channel, (void **)&seed);
      return -1;
    }
    /* 两遍 '$' 数段（首段后每段一个实参）：无静态数组上限。 */
    size_t arg_count = 0;
    for (const char *p = strchr(seed, '$'); p; p = strchr(p + 1, '$')) {
      arg_count++;
    }
    if (arg_count != param_count) {
      clux_context_diag(ctx->engine,
                        CLUX_DIAG_ERROR,
                        NULL,
                        "cross-module instantiation of '%s' expects %zu type "
                        "arguments, got %zu",
                        seed,
                        param_count,
                        arg_count);
      allocator_free(channel, (void **)&seed);
      return -1;
    }
    generic_instance_t *inst = generic_instance_find(env, seed);
    if (!inst) {
      inst = allocator_alloc(env->channel, sizeof(generic_instance_t));
      char *iname = NULL;
      if (inst) {
        memset(inst, 0, sizeof(*inst));
        size_t len = strlen(seed);
        iname = pass_arena_alloc(text_arena(ctx), len + 1);
        if (iname) {
          memcpy(iname, seed, len + 1);
          inst->name = iname;
          inst->def = def;
          inst->param_names = create_vec(env->channel);
          inst->args = create_vec(env->channel);
          inst->owned_args = 1; /* 建参前置位：半成品由 destroy 清 owned 实参 */
        }
      }
      if (!inst || !inst->name || !inst->param_names || !inst->args) {
        generic_instance_destroy(env, inst);
        clux_context_diag(
            ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
        allocator_free(channel, (void **)&seed);
        return -1;
      }
      int oom_args = 0;
      const char *seg = dollar + 1;
      for (size_t a = 0; a < param_count && !oom_args; a++) {
        const char *end = strchr(seg, '$');
        size_t seg_len = end ? (size_t)(end - seg) : strlen(seg);
        char *seg_text = allocator_alloc(env->channel, seg_len + 1);
        if (seg_text) {
          memcpy(seg_text, seg, seg_len);
          seg_text[seg_len] = '\0';
        }
        node_t *arg =
            seg_text ? sema_ident_leaf(ctx, env->channel, seg_text, &zero_loc)
                     : NULL;
        char *pname =
            generic_param_name(env->channel, (node_t *)vec_get(params, a));
        if (seg_text && arg) {
          vec_push(inst->param_names,
                   pname); /* 可 NULL：与 register 协议对齐 */
          vec_push(inst->args, arg);
          seg = end ? end + 1 : seg + seg_len;
        } else {
          if (pname) {
            allocator_free(env->channel, (void **)&pname);
          }
          if (arg) {
            delete_node(&arg);
          }
          oom_args = 1;
        }
        if (seg_text) {
          allocator_free(env->channel, (void **)&seg_text);
        }
      }
      if (oom_args) {
        generic_instance_destroy(env, inst);
        clux_context_diag(
            ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
        allocator_free(channel, (void **)&seed);
        return -1;
      }
      inst->materialized = 0;
      def->consumed = 1;
      vec_push(env->instances, inst);
    }
    allocator_free(channel, (void **)&seed);
  }
  return 0;
}

/* 使用点递归收集（下标形态）：SUBSCRIPT 的 base 是泛型名且全部实参
   名字形态 → 登记后整棵子树不再递归（fold 命中即整棵替换）；否则正常
   递归——嵌套使用点（List[List[i32]]）与复合实参（W[*i32]）的内层
   继续收集（外层非全名字形态不登记，运行期实例化兜底）。已登记 site
   跨轮幂等跳过。返回 0 成功 / -1 失败（diag 已报）。 */
static int collect_subscript(generic_env_t *env, node_t *node) {
  if (!node) {
    return 0;
  }
  if (generic_site_find(env, node)) {
    return 0;
  }
  if (node_get_kind(node) == CLUX_NODE_EXPR_SUBSCRIPT) {
    vec_t *children = node_get_children(node);
    node_t *sub_base =
        vec_get_size(children) > 0 ? (node_t *)vec_get(children, 0) : NULL;
    char *base_name =
        sema_is_name_form(sub_base)
            ? location_get(node_get_location(sub_base), env->channel)
            : NULL;
    if (base_name && generic_def_find(env, base_name)) {
      /* 批 22 协议：实参自 FIRST_ARG 起（children[1] 是 TYPE 槽，语义期
         恒 NULL——按旧 idx=1 起读会把 TYPE 槽误判为非名字形态，使用点
         漏登记 → 裸名存活到 check 报 undefined name）。 */
      size_t count = vec_get_size(children);
      size_t idx = CLUX_EXPR_SUBSCRIPT_FIRST_ARG;
      for (; idx < count; idx++) {
        if (!sema_is_name_form((node_t *)vec_get(children, idx))) {
          break;
        }
      }
      if (idx == count) {
        int failed = generic_instant_register(env, node, base_name);
        allocator_free(env->channel, (void **)&base_name);
        return failed;
      }
    }
    if (base_name) {
      allocator_free(env->channel, (void **)&base_name);
    }
    /* T2.2 跨模块使用点：mod::Base[args]——无本地 base 名但 base 为
       模块限定二元（"::"）。left 名无论是否命中 context 模块表都进
       collect_cross_subscript：未注册模块同样登记 cross_request，由
       编排器路由轮报 unknown module（否则树原样存活静默漏诊）。实参
       名字形态校验与请求登记/命中建档都在其内。 */
    if (!base_name && sub_base &&
        node_get_kind(sub_base) == CLUX_NODE_EXPR_BINARY) {
      node_t *sym = binary_node_get_symbol(sub_base);
      node_t *left = binary_node_get_left(sub_base);
      node_t *right = binary_node_get_right(sub_base);
      if (sym && location_is(node_get_location(sym), "::") &&
          sema_is_name_form(left) && sema_is_name_form(right)) {
        char *mod_name = location_get(node_get_location(left), env->channel);
        if (!mod_name) {
          clux_context_diag(env->ctx->engine,
                            CLUX_DIAG_ERROR,
                            NULL,
                            "pipeline out of memory");
          return -1;
        }
        clux_module_t *module =
            clux_context_get_module(env->ctx->engine, mod_name);
        int failed =
            collect_cross_subscript(env, node, sub_base, module, mod_name);
        allocator_free(env->channel, (void **)&mod_name);
        return failed;
      }
    }
  }
  vec_t *children = node_get_children(node);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    if (collect_subscript(env, (node_t *)vec_get(children, idx)) != 0) {
      return -1;
    }
  }
  return 0;
}

/* CALL 推导最小版（仅泛型 func 定义；值参数（N: usize）/泛型参数包/
   类型参数超 16 个跳过——运行期 exec 推导兜底，同旧管线 g(1) 行为）：
   泛型形参须全为裸类型参数（TYPE 槽 NULL）；从值形参类型标注为裸
   类型参数名的对位实参推断——实参经 exec_operand 求值 →
   clux_type_get_name 绑定（求值失败/diag 静默 clear 跳过）；同参数
   两处推断不同类型报冲突。推断全齐 → 拼名 base$T1$... 按名去重登记
   实例（args=owned 绑定叶）+ CALL site（fold 只换 callee 叶）。
   返回 0 成功或跳过 / -1 失败（diag 已报）。 */
static int
generic_infer_call(generic_env_t *env, node_t *call, generic_def_t *def) {
  pipe_ctx_t *ctx = env->ctx;
  node_t *decl = stmt_func_node_get_func_decl(def->stmt);
  node_t *generics = decl ? func_decl_node_get_generics(decl) : NULL;
  vec_t *gparams = generics ? node_get_children(generics) : NULL;
  size_t gcount = gparams ? vec_get_size(gparams) : 0;
  if (gcount == 0 || gcount > GENERIC_INFER_MAX_PARAMS) {
    return 0;
  }
  for (size_t idx = 0; idx < gcount; idx++) {
    node_t *param = (node_t *)vec_get(gparams, idx);
    if (node_get_kind(param) == CLUX_NODE_EXPR_REST ||
        generic_param_node_get_type(param)) {
      return 0; /* 值参数/参数包容纳不下值域绑定，交运行期 */
    }
  }
  char *tp[GENERIC_INFER_MAX_PARAMS] = {0};
  char *bound[GENERIC_INFER_MAX_PARAMS] = {0};
  for (size_t idx = 0; idx < gcount; idx++) {
    tp[idx] = generic_param_name(env->channel, (node_t *)vec_get(gparams, idx));
    if (!tp[idx]) {
      goto done; /* 无名泛型参数无法匹配：跳过 */
    }
  }
  {
    node_t *fparams = func_decl_node_get_params(decl);
    vec_t *fchildren = fparams ? node_get_children(fparams) : NULL;
    size_t fp_count = fchildren ? vec_get_size(fchildren) : 0;
    vec_t *call_children = node_get_children(call);
    size_t arg_count = vec_get_size(call_children) - 1;
    for (size_t f = 0; f < fp_count; f++) {
      node_t *fparam = (node_t *)vec_get(fchildren, f);
      if (node_get_kind(fparam) == CLUX_NODE_EXPR_REST) {
        break; /* 值包：对位推导止步 */
      }
      node_t *type = func_param_node_get_type(fparam);
      if (!type || node_get_kind(type) != CLUX_NODE_LITERAL_IDENTIFIER) {
        continue;
      }
      char *ttext = location_get(node_get_location(type), env->channel);
      if (!ttext) {
        goto oom;
      }
      size_t slot = (size_t)-1;
      for (size_t j = 0; j < gcount; j++) {
        if (tp[j] && strcmp(tp[j], ttext) == 0) {
          slot = j;
          break;
        }
      }
      allocator_free(env->channel, (void **)&ttext);
      if (slot == (size_t)-1 || f >= arg_count) {
        continue; /* 非泛型参数标注 / 实参缺位 */
      }
      clux_value_t *value =
          exec_operand(env->exec1, (node_t *)vec_get(call_children, f + 1));
      clux_context_clear_diags(env->exec1);
      /* 求值失败产出 error 值（非 NULL）：error 类型的名字是 "error"，
         绑定它会把坏实例名物化出来（调用点局部名字在 exec-1 顶层
         scope 不可见即走此路径），按推导失败跳过交运行期兜底。 */
      clux_type_t *vtype = value && !clux_value_is_error(value)
                               ? clux_value_get_type(value)
                               : NULL;
      const char *tname = vtype ? clux_type_get_name(vtype) : NULL;
      if (!tname) {
        continue; /* 求值失败/无名类型：静默跳过（运行期兜底） */
      }
      if (bound[slot]) {
        if (strcmp(bound[slot], tname) != 0) {
          clux_context_diag(ctx->engine,
                            CLUX_DIAG_ERROR,
                            node_get_location(call),
                            "cannot infer generic parameter '%s': "
                            "conflicting argument types",
                            tp[slot]);
          goto fail;
        }
        continue;
      }
      bound[slot] = dup_text(env->channel, tname);
      if (!bound[slot]) {
        goto oom;
      }
    }
    int complete = 1;
    for (size_t j = 0; j < gcount; j++) {
      if (!bound[j]) {
        complete = 0;
        break;
      }
    }
    if (!complete) {
      goto done; /* 推断不全：运行期推导兜底 */
    }
  }
  {
    string_t *joined = create_string(env->channel);
    if (!joined) {
      goto oom;
    }
    string_append_cstr(joined, def->name);
    for (size_t j = 0; j < gcount; j++) {
      string_append_cstr(joined, "$");
      string_append_cstr(joined, bound[j]);
    }
    generic_instance_t *inst =
        generic_instance_find(env, string_get_data(joined));
    if (inst) {
      delete_string(&joined);
      if (generic_site_push(env, call, inst, 1) != 0) {
        goto oom;
      }
      goto done;
    }
    inst = allocator_alloc(env->channel, sizeof(generic_instance_t));
    if (!inst) {
      delete_string(&joined);
      goto oom;
    }
    memset(inst, 0, sizeof(*inst));
    size_t len = string_get_size(joined);
    /* 实例名被物化定义名叶 loc 直接借用：投 mount_arena 跨 pass。 */
    inst->name = pass_arena_alloc(text_arena(ctx), len + 1);
    if (!inst->name) {
      delete_string(&joined);
      generic_instance_destroy(env, inst);
      goto oom;
    }
    memcpy(inst->name, string_get_data(joined), len + 1);
    delete_string(&joined);
    inst->def = def;
    inst->param_names = create_vec(env->channel);
    inst->args = create_vec(env->channel);
    if (!inst->param_names || !inst->args) {
      generic_instance_destroy(env, inst);
      goto oom;
    }
    inst->owned_args = 1; /* 建参前置位：半成品由 destroy 清 owned 实参 */
    node_t *callee = call_node_get_callee(call);
    int oom_args = 0;
    for (size_t j = 0; j < gcount && !oom_args; j++) {
      char *pname = dup_text(env->channel, tp[j]);
      node_t *arg = sema_ident_leaf(ctx,
                                    env->channel,
                                    bound[j],
                                    callee ? node_get_location(callee)
                                           : node_get_location(call));
      if (pname && arg) {
        vec_push(inst->param_names, pname);
        vec_push(inst->args, arg);
      } else {
        if (pname) {
          allocator_free(env->channel, (void **)&pname);
        }
        if (arg) {
          delete_node(&arg);
        }
        oom_args = 1;
      }
    }
    if (oom_args) {
      generic_instance_destroy(env, inst);
      goto oom;
    }
    inst->materialized = 0;
    def->consumed = 1;
    vec_push(env->instances, inst);
    if (generic_site_push(env, call, inst, 1) != 0) {
      goto oom;
    }
  }
  goto done;
oom:
  clux_context_diag(
      ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
  goto fail;
fail:
  for (size_t j = 0; j < gcount; j++) {
    if (tp[j]) {
      allocator_free(env->channel, (void **)&tp[j]);
    }
    if (bound[j]) {
      allocator_free(env->channel, (void **)&bound[j]);
    }
  }
  return -1;
done:
  for (size_t j = 0; j < gcount; j++) {
    if (tp[j]) {
      allocator_free(env->channel, (void **)&tp[j]);
    }
    if (bound[j]) {
      allocator_free(env->channel, (void **)&bound[j]);
    }
  }
  return 0;
}

/* CALL 推导收集：callee 名字形态命中泛型 STMT_FUNC 定义 → 尝试推导
   登记推导实例（fold 只换 callee 叶，实参保持递归）；已登记 site 的
   子树（SUBSCRIPT 将被整棵替换）不再下钻。
   返回 0 成功 / -1 失败（diag 已报）。 */
static int collect_call(generic_env_t *env, node_t *node) {
  if (!node) {
    return 0;
  }
  if (generic_site_find(env, node)) {
    return 0; /* 已登记子树：等待替换，不再下钻 */
  }
  if (node_get_kind(node) == CLUX_NODE_EXPR_CALL) {
    node_t *callee = call_node_get_callee(node);
    if (sema_is_name_form(callee)) {
      char *name = location_get(node_get_location(callee), env->channel);
      generic_def_t *def = name ? generic_def_find(env, name) : NULL;
      if (name) {
        allocator_free(env->channel, (void **)&name);
      }
      if (def && node_get_kind(def->stmt) == CLUX_NODE_STMT_FUNC &&
          generic_infer_call(env, node, def) != 0) {
        return -1;
      }
    }
  }
  vec_t *children = node_get_children(node);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    if (collect_call(env, (node_t *)vec_get(children, idx)) != 0) {
      return -1;
    }
  }
  return 0;
}

/* ---- 物化克隆（instantiate 态，旧 clone.c 四钩子搬运） ---- */

typedef struct inst_env_s {
  generic_env_t *genv;
  generic_instance_t *inst; /* 当前物化实例（param_names/args 只读借用） */
  const char *base_name;    /* 被物化泛型名（= inst->def->name） */
  vec_t *flattened; /* rest 形参铺平登记表（flat_param_t*，物化期专用） */
} inst_env_t;

/* 铺平登记项（#518 参数包实例化通道）：rest 值形参名 → 展开实参数。
   名文本与结构体投 mount_arena（树上合成叶 loc 跨 pass 借用，同实例名
   协议）；pack 只读借用实例 owned_pack TUPLE。 */
typedef struct flat_param_s {
  const char *name; /* rest 值形参名文本（mount_arena 固化） */
  node_t *pack;     /* owned_pack TUPLE（实例 args 借用，只读） */
  size_t count;     /* 铺平实参数（TUPLE 元素数） */
} flat_param_t;

static node_t *inst_clone(inst_env_t *menv, node_t *src);

/* 形参代换：identifier 文本命中形参名表 → 实参子树克隆。args 借用
   （SUBSCRIPT 首登）与 owned（推导首登）统一只读。 */
static node_t *inst_param_subst(inst_env_t *menv, node_t *node) {
  generic_env_t *env = menv->genv;
  char *text = location_get(node_get_location(node), env->channel);
  if (!text) {
    return NULL;
  }
  node_t *replacement = NULL;
  size_t count = vec_get_size(menv->inst->param_names);
  for (size_t idx = 0; idx < count; idx++) {
    const char *param = (const char *)vec_get(menv->inst->param_names, idx);
    if (!param || strcmp(param, text) != 0) {
      continue;
    }
    node_t *arg = (node_t *)vec_get(menv->inst->args, idx);
    if (arg) {
      replacement = inst_clone(menv, arg);
    }
    break;
  }
  allocator_free(env->channel, (void **)&text);
  return replacement;
}

/* 自引用折叠：SUBSCRIPT base 命中被物化泛型名（location_is 精确
   匹配）→ base$代换实参1$...（实参文本先经形参代换）。任一实参非
   identifier 叶不折叠（交通用克隆，运行期兜底）。合成名经
   sema_ident_leaf 进树。 */
static node_t *inst_self_instant(inst_env_t *menv, node_t *node) {
  generic_env_t *env = menv->genv;
  vec_t *children = node_get_children(node);
  node_t *base =
      vec_get_size(children) > 0 ? (node_t *)vec_get(children, 0) : NULL;
  if (!base || node_get_kind(base) != CLUX_NODE_LITERAL_IDENTIFIER ||
      vec_get_size(node_get_children(base)) != 0 ||
      !location_is(node_get_location(base), menv->base_name)) {
    return NULL;
  }
  string_t *joined = create_string(env->channel);
  if (!joined) {
    return NULL;
  }
  string_append_cstr(joined, menv->base_name);
  /* 批 22 协议：实参自 FIRST_ARG 起（children[1] 是 TYPE 槽，恒 NULL，
     按 idx=1 起读会静默 bail 掉递归泛型的自引用折叠）。 */
  for (size_t idx = CLUX_EXPR_SUBSCRIPT_FIRST_ARG; idx < vec_get_size(children);
       idx++) {
    node_t *arg = (node_t *)vec_get(children, idx);
    if (!arg || node_get_kind(arg) != CLUX_NODE_LITERAL_IDENTIFIER ||
        vec_get_size(node_get_children(arg)) != 0) {
      delete_string(&joined);
      return NULL;
    }
    char *text = location_get(node_get_location(arg), env->channel);
    if (!text) {
      delete_string(&joined);
      return NULL;
    }
    /* 实参是泛型形参 → 换成实例实参的文本（对位查形参名表）。 */
    size_t count = vec_get_size(menv->inst->param_names);
    for (size_t p = 0; p < count; p++) {
      const char *param = (const char *)vec_get(menv->inst->param_names, p);
      if (param && strcmp(param, text) == 0) {
        node_t *real_arg = (node_t *)vec_get(menv->inst->args, p);
        if (real_arg &&
            node_get_kind(real_arg) == CLUX_NODE_LITERAL_IDENTIFIER &&
            vec_get_size(node_get_children(real_arg)) == 0) {
          allocator_free(env->channel, (void **)&text);
          text = location_get(node_get_location(real_arg), env->channel);
        }
        break;
      }
    }
    if (!text) {
      delete_string(&joined);
      return NULL;
    }
    string_append_cstr(joined, "$");
    string_append_cstr(joined, text);
    allocator_free(env->channel, (void **)&text);
  }
  node_t *leaf = sema_ident_leaf(
      env->ctx, env->channel, string_get_data(joined), node_get_location(base));
  delete_string(&joined);
  return leaf;
}

/* ---- 参数包实例化通道（#518）：物化期 rest 形参铺平 ----
   白皮书 §6.4：rest 形参 `args: ...Args` 在实例物化克隆时展开为 N 个
   `args$<i>: <TUPLE[i]>` 具体形参；体内 `#len(args)` 折叠为 N 字面量、
   常量下标 `args[i]` 折叠为 `args$<i>` 名叶；动态下标物化期拒绝。
   cbe 白名单零改动（铺平后树内不再出现 owned_pack TUPLE）。 */

/* rest 类型槽操作数名叶 → 命中实例的包实参 TUPLE。未命中（cfunc 变参/
   非泛型 rest/操作数非名叶）返回 NULL：调用方交通用克隆。 */
static node_t *inst_pack_tuple(inst_env_t *menv, node_t *rest) {
  node_t *operand = rest_node_get_expr(rest);
  if (!operand || node_get_kind(operand) != CLUX_NODE_LITERAL_IDENTIFIER ||
      vec_get_size(node_get_children(operand)) != 0) {
    return NULL;
  }
  generic_env_t *env = menv->genv;
  char *text = location_get(node_get_location(operand), env->channel);
  if (!text) {
    return NULL;
  }
  node_t *pack = NULL;
  size_t count = vec_get_size(menv->inst->param_names);
  for (size_t idx = 0; idx < count; idx++) {
    const char *param = (const char *)vec_get(menv->inst->param_names, idx);
    if (param && strcmp(param, text) == 0) {
      node_t *arg = (node_t *)vec_get(menv->inst->args, idx);
      if (arg && node_get_kind(arg) == CLUX_NODE_EXPR_TUPLE) {
        pack = arg;
      }
      break;
    }
  }
  allocator_free(env->channel, (void **)&text);
  return pack;
}

/* 名叶 → 铺平登记项（按名文本匹配，首个命中；未命中返回 NULL）。 */
static flat_param_t *inst_flatten_lookup(inst_env_t *menv, node_t *leaf) {
  if (!leaf || node_get_kind(leaf) != CLUX_NODE_LITERAL_IDENTIFIER ||
      vec_get_size(node_get_children(leaf)) != 0) {
    return NULL;
  }
  generic_env_t *env = menv->genv;
  char *text = location_get(node_get_location(leaf), env->channel);
  if (!text) {
    return NULL;
  }
  flat_param_t *hit = NULL;
  for (size_t idx = 0; idx < vec_get_size(menv->flattened); idx++) {
    flat_param_t *flat = (flat_param_t *)vec_get(menv->flattened, idx);
    if (flat->name && strcmp(flat->name, text) == 0) {
      hit = flat;
      break;
    }
  }
  allocator_free(env->channel, (void **)&text);
  return hit;
}

/* N 字面量合成叶：文本 "<N>usize"（#len 影子返回 usize，typecheck 按
   后缀定型），投 mount_arena + synthetic（对齐 sema_ident_leaf 协议，
   豁免 check '$' 检查）。 */
static node_t *
inst_synth_numeric(inst_env_t *menv, size_t value, const location_t *ref) {
  generic_env_t *env = menv->genv;
  char buf[32];
  int len = snprintf(buf, sizeof(buf), "%zuusize", value);
  if (len <= 0 || (size_t)len >= sizeof(buf)) {
    return NULL;
  }
  char *owned = pass_arena_alloc(text_arena(env->ctx), (size_t)len + 1);
  node_t *node =
      owned ? create_node(env->channel, CLUX_NODE_LITERAL_NUMERIC) : NULL;
  if (!owned || !node) {
    if (node) {
      delete_node(&node);
    }
    return NULL;
  }
  memcpy(owned, buf, (size_t)len + 1);
  location_t loc = *ref;
  loc.begin.offset = owned;
  loc.end.offset = owned + len;
  location_mark_synthetic(&loc);
  node_set_location(node, &loc);
  return node;
}

/* #len(args) 折叠：内建名 len + 单实参名叶命中铺平表 → N 字面量叶。
   未命中返回 NULL：调用方交通用克隆。 */
static node_t *inst_rest_len_fold(inst_env_t *menv, node_t *node) {
  node_t *name = builtin_node_get_name(node);
  if (!name || !location_is(node_get_location(name), "len")) {
    return NULL;
  }
  if (builtin_node_get_arg_count(node) != 1) {
    return NULL;
  }
  flat_param_t *flat = inst_flatten_lookup(menv, builtin_node_get_arg(node, 0));
  if (!flat) {
    return NULL;
  }
  return inst_synth_numeric(menv, flat->count, node_get_location(node));
}

/* args[i] 折叠：base 名叶命中铺平表 + 常量下标 → args$<i> 合成名叶。
   非字面量/解析失败下标 → 物化期英文诊断（英文文案裁决）后交通用克隆；
   越界 → 不折叠不诊断（既有语义兜底，check 层报 undefined name）。 */
static node_t *inst_rest_index_fold(inst_env_t *menv, node_t *node) {
  generic_env_t *env = menv->genv;
  flat_param_t *flat = inst_flatten_lookup(menv, subscript_node_get_base(node));
  if (!flat) {
    return NULL;
  }
  if (subscript_node_get_arg_count(node) != 1) {
    return NULL;
  }
  node_t *index = subscript_node_get_arg(node, 0);
  char *text = index && node_get_kind(index) == CLUX_NODE_LITERAL_NUMERIC &&
                       vec_get_size(node_get_children(index)) == 0
                   ? location_get(node_get_location(index), env->channel)
                   : NULL;
  if (!text) {
    clux_context_diag(env->ctx->engine,
                      CLUX_DIAG_ERROR,
                      node_get_location(node),
                      "rest parameter '%s' requires a compile-time constant "
                      "index in an instantiated generic",
                      flat->name);
    return NULL;
  }
  char *end = NULL;
  unsigned long long value = strtoull(text, &end, 0);
  int ok = end && *end == '\0' && end != text;
  allocator_free(env->channel, (void **)&text);
  if (!ok) {
    clux_context_diag(env->ctx->engine,
                      CLUX_DIAG_ERROR,
                      node_get_location(node),
                      "rest parameter '%s' requires a compile-time constant "
                      "index in an instantiated generic",
                      flat->name);
    return NULL;
  }
  if ((size_t)value >= flat->count) {
    return NULL; /* 越界：不折叠，既有语义兜底 */
  }
  string_t *joined = create_string(env->channel);
  char idxbuf[24];
  int len = snprintf(idxbuf, sizeof(idxbuf), "%llu", value);
  if (!joined || len <= 0 || (size_t)len >= sizeof(idxbuf)) {
    delete_string(&joined);
    return NULL;
  }
  string_append_cstr(joined, flat->name);
  string_append_cstr(joined, "$");
  string_append_cstr(joined, idxbuf);
  node_t *leaf =
      sema_ident_leaf(env->ctx,
                      env->channel,
                      string_get_data(joined),
                      node_get_location(subscript_node_get_base(node)));
  delete_string(&joined);
  return leaf;
}

/* 包 TUPLE → N 个具体形参尾插 out（具名 args$<i> / 匿名 $rest$<i>，
   合成名经 sema_ident_leaf 进树）；具名时登记铺平表供体内折叠。
   返回 0 成功 / -1 OOM。 */
static int inst_expand_pack(inst_env_t *menv,
                            node_t *out,
                            node_t *pack,
                            const char *value_name,
                            const location_t *name_ref) {
  generic_env_t *env = menv->genv;
  size_t count = tuple_node_get_elem_count(pack);
  if (value_name) {
    flat_param_t *flat = pass_arena_alloc(text_arena(env->ctx), sizeof(*flat));
    if (!flat) {
      return -1;
    }
    flat->name = value_name;
    flat->pack = pack;
    flat->count = count;
    vec_push(menv->flattened, flat);
  }
  const char *base = value_name ? value_name : "$rest";
  for (size_t idx = 0; idx < count; idx++) {
    string_t *joined = create_string(env->channel);
    char idxbuf[24];
    int len = snprintf(idxbuf, sizeof(idxbuf), "$%zu", idx);
    if (!joined || len <= 0 || (size_t)len >= sizeof(idxbuf)) {
      delete_string(&joined);
      return -1;
    }
    string_append_cstr(joined, base);
    string_append_cstr(joined, idxbuf);
    node_t *name = sema_ident_leaf(
        env->ctx, env->channel, string_get_data(joined), name_ref);
    delete_string(&joined);
    node_t *fresh = name ? create_func_param_node(env->channel) : NULL;
    if (!fresh) {
      return -1;
    }
    func_param_node_set_name(fresh, name);
    func_param_node_set_type(fresh,
                             inst_clone(menv, tuple_node_get_elem(pack, idx)));
    if (!func_param_node_get_type(fresh)) {
      delete_node(&fresh);
      return -1;
    }
    node_add_child(out, fresh);
  }
  return 0;
}

/* 形参表专用克隆（FUNC_PARAMS 分流）：rest 形参（FUNC_PARAM type 槽
   EXPR_REST / 裸 EXPR_REST 直插）命中包 TUPLE → 铺平为 N 个具体形参；
   未命中逐 child 交通用克隆（NULL 槽保留下标）。 */
static node_t *inst_clone_params(inst_env_t *menv, node_t *src) {
  generic_env_t *env = menv->genv;
  node_t *out = create_node(env->channel, CLUX_NODE_FUNC_PARAMS);
  if (!out) {
    return NULL;
  }
  node_set_location(out, node_get_location(src));
  vec_t *children = node_get_children(src);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    node_t *child = (node_t *)vec_get(children, idx);
    node_t *rest = NULL;
    node_t *name_leaf = NULL;
    if (child && node_get_kind(child) == CLUX_NODE_FUNC_PARAM) {
      rest = func_param_node_get_type(child);
      name_leaf = func_param_node_get_name(child);
    } else if (child) {
      rest = child; /* 形参表直插的匿名 `...Args`（parser 裸名路径） */
    }
    if (rest && node_get_kind(rest) == CLUX_NODE_EXPR_REST) {
      node_t *pack = inst_pack_tuple(menv, rest);
      if (pack) {
        /* 具名取原树叶名文本（mount_arena 固化，体内折叠按名命中）；
           无名走 $rest 合成前缀且不登记（体内无可引用名）。 */
        const char *value_name = NULL;
        const location_t *name_ref = node_get_location(child);
        if (name_leaf &&
            node_get_kind(name_leaf) == CLUX_NODE_LITERAL_IDENTIFIER &&
            vec_get_size(node_get_children(name_leaf)) == 0) {
          char *text = location_get(node_get_location(name_leaf), env->channel);
          if (!text) {
            return NULL;
          }
          size_t len = strlen(text) + 1;
          char *owned = pass_arena_alloc(text_arena(env->ctx), len);
          if (owned) {
            memcpy(owned, text, len);
            name_ref = node_get_location(name_leaf);
          }
          allocator_free(env->channel, (void **)&text);
          if (!owned) {
            return NULL;
          }
          value_name = owned;
        }
        if (inst_expand_pack(menv, out, pack, value_name, name_ref) != 0) {
          return NULL;
        }
        continue;
      }
    }
    node_t *copy = child ? inst_clone(menv, child) : NULL;
    if (!copy) {
      node_add_child(out, NULL); /* 通用克隆失败：槽 NULL（同 inst_clone） */
      continue;
    }
    node_add_child(out, copy);
  }
  return out;
}

/* 物化克隆（instantiate 态四钩子）：GENERIC_PARAMS → NULL 槽（实例
   非泛型）；LITERAL_IDENTIFIER 形参代换；EXPR_SUBSCRIPT 自引用折叠；
   base 名叶子（SYMBOL/LITERAL_IDENTIFIER 无孩子）通用改名
   （location_is 精确匹配 → loc 改指实例名 + synthetic，line/col/
   filename 保留）。其余走通用深克隆（工作树 channel——物化体随后续
   轮安装段安装、最终经步骤⑥克隆进 arena）。 */
static node_t *inst_clone(inst_env_t *menv, node_t *src) {
  if (!src) {
    return NULL;
  }
  node_kind_t kind = node_get_kind(src);
  if (kind == CLUX_NODE_GENERIC_PARAMS) {
    return NULL; /* GENERICS 槽置 NULL：实例体非泛型 */
  }
  if (kind == CLUX_NODE_LITERAL_IDENTIFIER) {
    node_t *substituted = inst_param_subst(menv, src);
    if (substituted) {
      return substituted;
    }
  }
  if (kind == CLUX_NODE_EXPR_SUBSCRIPT) {
    /* 参数包下标折叠优先（args[i] → args$<i>），再自引用折叠。 */
    node_t *folded = inst_rest_index_fold(menv, src);
    if (folded) {
      return folded;
    }
    folded = inst_self_instant(menv, src);
    if (folded) {
      return folded;
    }
  }
  if (kind == CLUX_NODE_EXPR_BUILTIN) {
    /* 参数包 #len 折叠：#len(args) → N 字面量叶。 */
    node_t *folded = inst_rest_len_fold(menv, src);
    if (folded) {
      return folded;
    }
  }
  if (kind == CLUX_NODE_FUNC_PARAMS) {
    /* 形参表分流：rest 形参命中包 → 铺平为 N 个具体形参。 */
    return inst_clone_params(menv, src);
  }
  node_t *out = create_node(menv->genv->channel, kind);
  if (!out) {
    return NULL;
  }
  location_t loc = *node_get_location(src);
  vec_t *children = node_get_children(src);
  if (vec_get_size(children) == 0 &&
      (kind == CLUX_NODE_SYMBOL || kind == CLUX_NODE_LITERAL_IDENTIFIER) &&
      location_is(node_get_location(src), menv->base_name)) {
    /* 定义名名叶通用改名 → 实例名（旧 clone renames 钩子语义）。 */
    size_t len = strlen(menv->inst->name);
    loc.begin.offset = menv->inst->name;
    loc.end.offset = menv->inst->name + len;
    location_mark_synthetic(&loc);
  }
  node_set_location(out, &loc);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    node_t *child = (node_t *)vec_get(children, idx);
    if (!child) {
      node_add_child(out, NULL); /* NULL 槽保留下标 */
      continue;
    }
    node_t *copy = inst_clone(menv, child);
    if (!copy) {
      node_add_child(out, NULL); /* GENERICS 摘除 / 克隆失败：槽 NULL */
      continue;
    }
    node_add_child(out, copy);
  }
  return out;
}

/* pending 实例物化：遍历实例表，未物化条目经 instantiate 态克隆定义
   语句拼接 prog 尾（下一轮安装段 exec_node 安装、使用点收集驱动
   收敛——实例体内引用其他泛型经形参代换后成显形下标，靠下一轮登记
   驱动物化）。拼了体置 *again 再循环。
   返回 0 成功 / -1 失败（OOM diag 已报）。 */
static int inst_materialize(generic_env_t *env, node_t *tree_in, int *again) {
  clux_sema_t *sema = env->ctx->sema;
  for (size_t idx = 0; idx < vec_get_size(env->instances); idx++) {
    generic_instance_t *inst =
        (generic_instance_t *)vec_get(env->instances, idx);
    if (inst->materialized) {
      continue;
    }
    if (sema) {
      /* T2.2 跨 run 防重复尾插：编排器对同一 sema 复跑管线（路由轮/
         终跑）时 genv 每 run 重建而树跨 run 保留——树上已拼过同名物化
         体，命中 sema 持久表即只补标记不再克隆尾插。 */
      int done = 0;
      for (size_t m = 0; m < vec_get_size(sema->materialized_names); m++) {
        if (strcmp((char *)vec_get(sema->materialized_names, m), inst->name) ==
            0) {
          done = 1;
          break;
        }
      }
      if (done) {
        inst->materialized = 1;
        continue;
      }
    }
    inst_env_t menv;
    menv.genv = env;
    menv.inst = inst;
    menv.base_name = inst->def->name;
    menv.flattened = create_vec(env->channel); /* 参数包铺平登记表 */
    node_t *body = menv.flattened ? inst_clone(&menv, inst->def->stmt) : NULL;
    if (!body) {
      delete_vec(&menv.flattened);
      clux_context_diag(
          env->ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
      return -1;
    }
    node_add_child(tree_in, body);
    delete_vec(&menv.flattened); /* 登记项文本/结构在 arena，随 pass 释放 */
    inst->materialized = 1;
    *again = 1;
    if (sema) {
      allocator_t *channel = clux_context_get_allocator(env->ctx->engine);
      size_t len = strlen(inst->name) + 1;
      char *mark = allocator_alloc(channel, len);
      if (!mark) {
        clux_context_diag(
            env->ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
        return -1;
      }
      memcpy(mark, inst->name, len);
      (void)vec_push(sema->materialized_names, mark);
    }
  }
  return 0;
}

/* 收敛后使用点折叠（fold）：SUBSCRIPT site 整棵换实例名 identifier
   （loc 借 base 叶）；CALL site 只换 callee 叶（实参继续下钻）。
   收集后树无结构变动（安装游标已越过前缀、物化只尾插），节点指针
   即真相。返回 0 成功 / -1 失败（OOM diag 已报）。 */
int generic_fold_sites(generic_env_t *env, node_t *node) {
  if (!node) {
    return 0;
  }
  vec_t *children = node_get_children(node);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    node_t *child = (node_t *)vec_get(children, idx);
    if (!child) {
      continue;
    }
    generic_site_t *hit = generic_site_find(env, child);
    if (hit && !hit->is_call) {
      vec_t *sub = node_get_children(child);
      node_t *sub_base =
          vec_get_size(sub) > 0 ? (node_t *)vec_get(sub, 0) : NULL;
      /* T2.2 跨模块实例：mod::InstName——保留 base 的模块名叶与 "::"
         symbol 叶，右叶换实例名，整体降为普通 :: 二元（后续按导出名
         解析）。先建叶与新壳再 detach：OOM 路径不碰旧树。 */
      if (hit->inst->cross) {
        node_t *bleft = sub_base ? binary_node_get_left(sub_base) : NULL;
        node_t *bsym = sub_base ? binary_node_get_symbol(sub_base) : NULL;
        if (!bleft || !bsym) {
          clux_context_diag(env->ctx->engine,
                            CLUX_DIAG_ERROR,
                            NULL,
                            "cross-module instance site missing base parts");
          return -1;
        }
        node_t *ileaf = sema_ident_leaf(env->ctx,
                                        env->channel,
                                        hit->inst->name,
                                        node_get_location(sub_base));
        node_t *scoped = create_binary_node(env->channel);
        if (!ileaf || !scoped) {
          delete_node(&ileaf);
          delete_node(&scoped);
          clux_context_diag(env->ctx->engine,
                            CLUX_DIAG_ERROR,
                            NULL,
                            "pipeline out of memory");
          return -1;
        }
        node_set_location(scoped, node_get_location(sub_base));
        /* 先从旧 base 摘下（置 NULL 不释放）再装入新壳，避免
           delete_node(&child) 连带释放已移交的节点。 */
        binary_node_set_left(sub_base, NULL);
        binary_node_set_symbol(sub_base, NULL);
        binary_node_set_left(scoped, bleft);
        binary_node_set_symbol(scoped, bsym);
        binary_node_set_right(scoped, ileaf);
        node_set_child(node, idx, scoped);
        delete_node(&child); /* 旧 SUBSCRIPT 壳：right/args/TYPE 随之释放 */
        continue;            /* 整棵已替换，不再下钻 */
      }
      node_t *leaf = sema_ident_leaf(env->ctx,
                                     env->channel,
                                     hit->inst->name,
                                     sub_base ? node_get_location(sub_base)
                                              : node_get_location(child));
      if (!leaf) {
        clux_context_diag(
            env->ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
        return -1;
      }
      node_set_child(node, idx, leaf);
      delete_node(&child);
      continue; /* 整棵已替换，不再下钻 */
    }
    if (hit && hit->is_call) {
      node_t *callee = call_node_get_callee(child);
      node_t *leaf = sema_ident_leaf(env->ctx,
                                     env->channel,
                                     hit->inst->name,
                                     callee ? node_get_location(callee)
                                            : node_get_location(child));
      if (!leaf) {
        clux_context_diag(
            env->ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
        return -1;
      }
      call_node_set_callee(child, leaf);
      if (callee) {
        delete_node(&callee);
      }
      /* 实参继续下钻（callee 已换新叶） */
    }
    if (generic_fold_sites(env, child) != 0) {
      return -1;
    }
  }
  return 0;
}

/* 被消费泛型定义摘除（收敛后、克隆输出前）：有实例的消费体从 prog
   倒序摘除即删（对齐旧 emit sema_emit_generic_replaced 语义）；无
   实例模板保留（复合实参 W[*i32] 运行期实例化兜底）。 */
void generic_remove_consumed_defs(generic_env_t *env, node_t *tree_in) {
  vec_t *children = node_get_children(tree_in);
  for (size_t idx = vec_get_size(children); idx-- > 0;) {
    node_t *stmt = (node_t *)vec_get(children, idx);
    if (!stmt || !generic_stmt_is_def(stmt)) {
      continue;
    }
    generic_def_t *def = generic_def_find_by_stmt(env, stmt);
    if (!def || !def->consumed) {
      continue;
    }
    node_t *removed = (node_t *)vec_erase(children, idx);
    delete_node(&removed);
  }
}

/* ---- 实例约束检查条目登记（T12 修④） ---- */

/* 实例条目清理：sema 可跨 walk 复用，前次残留条目的克隆随本函数释放
   （inst_stmt 借用旧固化树——final arena 先行销毁，绝不触碰）。 */
static void generic_instance_bodies_clear(clux_sema_t *sema) {
  allocator_t *channel = clux_context_get_allocator(sema->ctx);
  for (size_t idx = 0; idx < vec_get_size(sema->instance_bodies); idx++) {
    sema_instance_body_t *body =
        (sema_instance_body_t *)vec_get(sema->instance_bodies, idx);
    if (body->stmt) {
      delete_node(&body->stmt);
    }
    allocator_free(channel, (void **)&body->base);
    allocator_free(channel, (void **)&body->name);
    for (size_t p = 0; p < vec_get_size(body->param_names); p++) {
      char *param = (char *)vec_get(body->param_names, p);
      allocator_free(channel, (void **)&param);
    }
    delete_vec(&body->param_names);
    for (size_t a = 0; a < vec_get_size(body->args); a++) {
      node_t *arg = (node_t *)vec_get(body->args, a);
      if (arg) {
        delete_node(&arg);
      }
    }
    delete_vec(&body->args);
    if (body->pack_arg) {
      delete_node(&body->pack_arg);
    }
    allocator_free(channel, (void **)&body);
  }
  vec_resize(sema->instance_bodies, 0);
}

/* 实例元数据登记（T12 修④）：为每个实例建 §8.9 P12 约束检查条目——
   泛型定义原树（含约束槽）随 generic_remove_consumed_defs 删除、下标实参
   随 fold 删除、工作树最终销毁，条目对 stmt 与 args 全部深克隆为 sema
   独立持有（channel）；param_names/base/name 亦独立拷贝。inst_stmt
   留空：固化树克隆后节点指针全变，由 语义期残段 按声明名回填。
   必须在 fold 之前调用（借用实参此时存活）。返回 0 成功 / -1 失败。 */
int generic_instance_bodies_register(pipe_ctx_t *ctx, generic_env_t *genv) {
  clux_sema_t *sema = ctx->sema;
  allocator_t *channel = clux_context_get_allocator(ctx->engine);
  generic_instance_bodies_clear(sema);
  for (size_t idx = 0; idx < vec_get_size(genv->instances); idx++) {
    generic_instance_t *inst =
        (generic_instance_t *)vec_get(genv->instances, idx);
    if (!inst->def || !inst->def->stmt) {
      continue;
    }
    sema_instance_body_t *body =
        allocator_alloc(channel, sizeof(sema_instance_body_t));
    if (!body) {
      goto oom;
    }
    memset(body, 0, sizeof(*body));
    body->stmt = solidify_clone_tree(channel, inst->def->stmt);
    body->param_names = create_vec(channel);
    body->args = create_vec(channel);
    body->base = dup_text(channel, inst->def->name);
    body->name = dup_text(channel, inst->name);
    if (!body->stmt || !body->param_names || !body->args || !body->base ||
        !body->name) {
      goto oom;
    }
    for (size_t p = 0; p < vec_get_size(inst->param_names); p++) {
      const char *src = (const char *)vec_get(inst->param_names, p);
      char *copy = src ? dup_text(channel, src) : NULL;
      if (src && !copy) {
        goto oom;
      }
      vec_push(body->param_names, copy);
    }
    for (size_t a = 0; a < vec_get_size(inst->args); a++) {
      node_t *arg = (node_t *)vec_get(inst->args, a);
      node_t *copy = arg ? solidify_clone_tree(channel, arg) : NULL;
      if (arg && !copy) {
        goto oom;
      }
      vec_push(body->args, copy);
    }
    if (vec_push(sema->instance_bodies, body) == 0) {
      goto oom;
    }
    continue;
  oom:
    if (body) {
      if (body->stmt) {
        delete_node(&body->stmt);
      }
      allocator_free(channel, (void **)&body->base);
      allocator_free(channel, (void **)&body->name);
      if (body->param_names) {
        for (size_t p = 0; p < vec_get_size(body->param_names); p++) {
          char *param = (char *)vec_get(body->param_names, p);
          allocator_free(channel, (void **)&param);
        }
        delete_vec(&body->param_names);
      }
      if (body->args) {
        for (size_t a = 0; a < vec_get_size(body->args); a++) {
          node_t *copy = (node_t *)vec_get(body->args, a);
          if (copy) {
            delete_node(&copy);
          }
        }
        delete_vec(&body->args);
      }
      allocator_free(channel, (void **)&body);
    }
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return -1;
  }
  return 0;
}

/* ---- 步骤④：全树按名折叠 ---- */

/* names 命中判定 + 折叠替换：identifier 命中常量表 → lookup 取值
   渲染 → node_set_child 原位替换（自动设 parent）→ 旧节点即删。
   返回 0 成功 / -1 失败（diag 已报）。 */
int solidify_fold_children(pipe_ctx_t *ctx,
                           clux_context_t *exec1,
                           allocator_t *facade,
                           vec_t *names,
                           node_t *node) {
  if (!node) {
    return 0;
  }
  vec_t *children = node_get_children(node);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    node_t *child = (node_t *)vec_get(children, idx);
    if (!child) {
      continue;
    }
    if (node_get_kind(child) == CLUX_NODE_LITERAL_IDENTIFIER &&
        vec_get_size(names) > 0) {
      allocator_t *channel = clux_context_get_allocator(ctx->engine);
      char *name = location_get(node_get_location(child), channel);
      const char *hit = NULL;
      if (name) {
        for (size_t n = 0; n < vec_get_size(names); n++) {
          const char *entry = (const char *)vec_get(names, n);
          if (entry && strcmp(entry, name) == 0) {
            hit = entry;
            break;
          }
        }
        allocator_free(channel, (void **)&name);
      }
      if (hit) {
        /* ".&" 操作数豁免（T12 修③消费点限制）：后缀取址的操作数保留
           名字叶——折叠成字面量后 typecheck 的地址常量白名单（纯名字
           形态）不再匹配，且字面量取址会让运行期函数体静默消费
           comptime 指针（*i32 指向编译期存储）。保留名字后：模块级
           由 modvar 循环安装的常量影子定型；函数体内查无此名报
           "undefined name"（comptime 指针不允许运行期消费）。 */
        int is_addr_operand = 0;
        if (node_get_kind(node) == CLUX_NODE_EXPR_BINARY &&
            !binary_node_get_right(node) &&
            binary_node_get_left(node) == child) {
          char *op = location_get(
              node_get_location(binary_node_get_symbol(node)), channel);
          if (op && strcmp(op, ".&") == 0) {
            is_addr_operand = 1;
          }
          if (op) {
            allocator_free(channel, (void **)&op);
          }
        }
        if (is_addr_operand) {
          continue; /* 名字叶无 children，跳过折叠与递归 */
        }
        clux_value_t *value =
            clux_context_lookup(exec1, hit, node_get_location(child));
        if (fwd_exec1_diag(ctx, exec1, child)) {
          return -1;
        }
        if (is_real_error(value)) {
          value_diag(ctx, child, value);
          return -1;
        }
        node_t *lit = solidify_render_literal(
            ctx, facade, value, node_get_location(child));
        if (!lit) {
          clux_context_diag(ctx->engine,
                            CLUX_DIAG_ERROR,
                            node_get_location(child),
                            "cannot fold comptime constant '%s' to a literal",
                            hit);
          return -1;
        }
        node_set_child(node, idx, lit);
        delete_node(&child); /* 旧 identifier 即删（不再进 detached） */
        continue;            /* 字面量无 children，无需递归 */
      }
    }
    if (solidify_fold_children(ctx, exec1, facade, names, child) != 0) {
      return -1;
    }
  }
  return 0;
}

/* ---- 步骤②c：extends 成员迁移展开（#409，delta-design §2.4） ---- */

#define PA_EXTENDS_MAX_DEPTH 64 /* 展开递归深上限（环防御，静态栈） */

/* 顶层声明名表条目：class 与非 class（struct 等）都登记——extends
   宾语命中非 class 条目时按身份不符报错。 */
typedef struct classext_entry_s {
  char *name;   /* channel 持有名文本 */
  node_t *stmt; /* 工作树借用（展开对象，不持有） */
  int is_class;
  int expanded;
} classext_entry_t;

/* 展开路径名字栈：进入展开压自身名，基类名命中即环（覆盖自环
   A extends A 与链环 A↔B）。 */
typedef struct classext_stack_s {
  const char *names[PA_EXTENDS_MAX_DEPTH];
  size_t depth;
} classext_stack_t;

static int classext_stack_has(const classext_stack_t *stack, const char *name) {
  for (size_t idx = 0; idx < stack->depth; idx++) {
    if (strcmp(stack->names[idx], name) == 0) {
      return 1;
    }
  }
  return 0;
}

/* 名字节点文本（channel 分配，调用方释放）；非名字形态返回 NULL。 */
static char *classext_name_text(allocator_t *channel, node_t *name_node) {
  if (!sema_is_name_form(name_node)) {
    return NULL;
  }
  return location_get(node_get_location(name_node), channel);
}

/* class 成员名节点：FIELD/VAR/FUNC/TYPE 四形态提名；STRUCT_EMBED
   无名（嵌入类型不占名）返回 NULL——不参与同名判定（#409 修订：
   嵌入成员只随迁移克隆，冲突判定留后续批次）。 */
static node_t *classext_member_name(node_t *member) {
  if (!member) {
    return NULL;
  }
  switch (node_get_kind(member)) {
  case CLUX_NODE_FIELD:
    return field_node_get_name(member);
  case CLUX_NODE_STMT_VAR:
    return stmt_var_node_get_name(member);
  case CLUX_NODE_STMT_FUNC: {
    node_t *decl = stmt_func_node_get_func_decl(member);
    return decl ? func_decl_node_get_name(decl) : NULL;
  }
  case CLUX_NODE_STMT_TYPE:
    return stmt_type_node_get_name(member);
  default:
    return NULL;
  }
}

/* 两遍查表：优先有 body 的完整 class 定义（decl+def 对两遍定型），
   回退首个匹配（前向声明壳也命中——环/身份判定可用）。 */
static classext_entry_t *classext_lookup(vec_t *table, const char *name) {
  classext_entry_t *fallback = NULL;
  for (size_t idx = 0; idx < vec_get_size(table); idx++) {
    classext_entry_t *entry = (classext_entry_t *)vec_get(table, idx);
    if (strcmp(entry->name, name) != 0) {
      continue;
    }
    if (entry->is_class) {
      node_t *decl = stmt_class_node_get_class_decl(entry->stmt);
      if (decl && class_decl_node_get_body(decl)) {
        return entry;
      }
    }
    if (!fallback) {
      fallback = entry;
    }
  }
  return fallback;
}

/* 同名判定：既有成员（含已前插的祖先链与子类本体）中找 member 的
   同名者；命中返回其成员节点（借用），未命中返回 NULL。文本匹配
   经 channel 临时分配即时释放。 */
static node_t *classext_find_same_name(allocator_t *channel,
                                       node_t *dst_members,
                                       node_t *member) {
  node_t *member_name = classext_member_name(member);
  char *member_text = classext_name_text(channel, member_name);
  if (!member_text) {
    return NULL;
  }
  node_t *hit = NULL;
  vec_t *children = node_get_children(dst_members);
  for (size_t idx = 0; idx < vec_get_size(children); idx++) {
    node_t *wrapper = (node_t *)vec_get(children, idx);
    node_t *existing = wrapper ? class_member_node_get_member(wrapper) : NULL;
    char *existing_text =
        classext_name_text(channel, classext_member_name(existing));
    if (existing_text && strcmp(existing_text, member_text) == 0) {
      hit = existing;
    }
    if (existing_text) {
      allocator_free(channel, (void **)&existing_text);
    }
    if (hit) {
      break;
    }
  }
  allocator_free(channel, (void **)&member_text);
  return hit;
}

/* 单类递归展开：先置 expanded（重复到达零操作），取走 EXTENDS 槽
   （node_set_child 换指针不删旧节点——持有 base_expr 由本函数单一
   出口释放；清槽失败即失败也保证树上无继承链残留）；基类展开完成
   后其成员深克隆按源码序前插（pub 随 CLASS_MEMBER 包装保留）。
   同名双方法 = 覆盖、同名双属性 = 遮罩（基类副本跳过，子类后写者
   胜，类型可不同）；其余同名组合 = 布局冲突报错。返回 0 成功 /
   -1 失败（diag 已报）。 */
static int classext_expand_rec(pipe_ctx_t *ctx,
                               allocator_t *channel,
                               vec_t *table,
                               classext_stack_t *stack,
                               classext_entry_t *entry) {
  entry->expanded = 1;
  node_t *decl = stmt_class_node_get_class_decl(entry->stmt);
  node_t *base_expr = decl ? class_decl_node_get_extends(decl) : NULL;
  if (!decl || !base_expr) {
    return 0;
  }
  class_decl_node_set_extends(decl, NULL);
  int result = 0;
  int pushed = 0;
  char *base_name = NULL;
  if (class_decl_node_get_generics(decl)) {
    clux_context_diag(ctx->engine,
                      CLUX_DIAG_ERROR,
                      node_get_location(base_expr),
                      "extends on generic class '%s' is not supported",
                      entry->name);
    result = -1;
    goto done;
  }
  base_name = classext_name_text(channel, base_expr);
  if (!base_name) {
    clux_context_diag(
        ctx->engine,
        CLUX_DIAG_ERROR,
        node_get_location(base_expr),
        "extends base must be a simple class name in this module");
    result = -1;
    goto done;
  }
  /* 无体前向声明壳：仅清槽零迁移（#409 修订）。走 done_name 释放
     base_name（pushed 尚未置位，仅释放不弹栈）。壳带 extends 已由
     parser 层拒绝（2026-12-08 裁决：class 声明只是占位协议，不携带
     继承信息——此处仅防御非 parser 来源的手工树，静默清槽零迁移）。 */
  if (!class_decl_node_get_body(decl)) {
    goto done_name;
  }
  if (stack->depth >= PA_EXTENDS_MAX_DEPTH) {
    clux_context_diag(ctx->engine,
                      CLUX_DIAG_ERROR,
                      node_get_location(base_expr),
                      "extends chain too deep at class '%s'",
                      entry->name);
    result = -1;
    goto done_name; /* base_name 已分配须释放（pushed 尚未置位，不弹栈） */
  }
  stack->names[stack->depth++] = entry->name;
  pushed = 1;
  if (classext_stack_has(stack, base_name)) {
    clux_context_diag(ctx->engine,
                      CLUX_DIAG_ERROR,
                      node_get_location(base_expr),
                      "extends cycle detected at class '%s'",
                      base_name);
    result = -1;
    goto done_name;
  }
  classext_entry_t *base = classext_lookup(table, base_name);
  if (!base) {
    clux_context_diag(ctx->engine,
                      CLUX_DIAG_ERROR,
                      node_get_location(base_expr),
                      "unknown base class '%s' in extends clause",
                      base_name);
    result = -1;
    goto done_name;
  }
  if (!base->is_class) {
    clux_context_diag(ctx->engine,
                      CLUX_DIAG_ERROR,
                      node_get_location(base_expr),
                      "cannot extend '%s': only class extends class is allowed",
                      base_name);
    result = -1;
    goto done_name;
  }
  node_t *base_decl = stmt_class_node_get_class_decl(base->stmt);
  if (base_decl && class_decl_node_get_generics(base_decl)) {
    clux_context_diag(ctx->engine,
                      CLUX_DIAG_ERROR,
                      node_get_location(base_expr),
                      "extends on generic class '%s' is not supported",
                      base_name);
    result = -1;
    goto done_name;
  }
  /* 先展开基类（链式迁移：基类的基类成员已就位后再整体克隆）。 */
  if (classext_expand_rec(ctx, channel, table, stack, base) != 0) {
    result = -1;
    goto done_name;
  }
  node_t *base_body = base_decl ? class_decl_node_get_body(base_decl) : NULL;
  if (!base_body) {
    clux_context_diag(ctx->engine,
                      CLUX_DIAG_ERROR,
                      node_get_location(base_expr),
                      "cannot extend '%s': base class has no body",
                      base_name);
    result = -1;
    goto done_name;
  }
  {
    node_t *dst_members = class_decl_node_get_body(decl);
    vec_t *dst_children = node_get_children(dst_members);
    size_t insert_at = 0;
    size_t base_count = class_members_node_get_member_count(base_body);
    for (size_t m = 0; m < base_count; m++) {
      node_t *wrapper = class_members_node_get_member(base_body, m);
      node_t *member = wrapper ? class_member_node_get_member(wrapper) : NULL;
      node_t *hit = classext_find_same_name(channel, dst_members, member);
      if (hit) {
        if (member && node_get_kind(member) == CLUX_NODE_STMT_FUNC &&
            node_get_kind(hit) == CLUX_NODE_STMT_FUNC) {
          continue; /* 同名方法覆盖：基类副本跳过（子类后写者胜） */
        }
        if (member && node_get_kind(member) == CLUX_NODE_STMT_VAR &&
            node_get_kind(hit) == CLUX_NODE_STMT_VAR) {
          continue; /* 同名属性遮罩：基类副本跳过（子类后写者胜，
                       类型可不同——属性是类型命名空间全局值，重写
                       不触实例布局，2026-12-05 裁决） */
        }
        char *member_text =
            classext_name_text(channel, classext_member_name(member));
        clux_context_diag(ctx->engine,
                          CLUX_DIAG_ERROR,
                          node_get_location(wrapper),
                          "duplicate member '%s' in class '%s': "
                          "only methods and attributes can be overridden",
                          member_text ? member_text : "<anonymous>",
                          entry->name);
        if (member_text) {
          allocator_free(channel, (void **)&member_text);
        }
        result = -1;
        goto done_name;
      }
      node_t *copy = solidify_clone_tree(channel, wrapper);
      if (!copy) {
        clux_context_diag(
            ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
        result = -1;
        goto done_name;
      }
      vec_insert(dst_children, insert_at++, copy);
    }
  }
done_name:
  if (pushed) {
    stack->depth--;
  }
  if (base_name) {
    allocator_free(channel, (void **)&base_name);
  }
done:
  delete_node(&base_expr);
  return result;
}

/* 步骤②c 驱动：顶层声明名表一次预收集（后定义基类天然支持；
   comptime if 拼接后的 prog 即语义顶层——嵌套 class 不在批 1
   处理面，#409 修订注记）→ 按表序逐类递归展开。 */
int classext_expand(pipe_ctx_t *ctx, allocator_t *channel, node_t *tree_in) {
  vec_t *table = create_vec(channel);
  if (!table) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return -1;
  }
  int result = 0;
  vec_t *top = node_get_children(tree_in);
  for (size_t idx = 0; idx < vec_get_size(top); idx++) {
    node_t *stmt = (node_t *)vec_get(top, idx);
    int is_class = node_get_kind(stmt) == CLUX_NODE_STMT_CLASS;
    node_t *name_node = NULL;
    if (is_class) {
      node_t *decl = stmt_class_node_get_class_decl(stmt);
      name_node = decl ? class_decl_node_get_name(decl) : NULL;
    } else {
      name_node = sema_stmt_name_node(stmt);
    }
    char *name = classext_name_text(channel, name_node);
    if (!name) {
      continue; /* 匿名/非声明语句不入表 */
    }
    classext_entry_t *entry =
        allocator_alloc(channel, sizeof(classext_entry_t));
    if (!entry) {
      allocator_free(channel, (void **)&name);
      clux_context_diag(
          ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
      result = -1;
      goto cleanup;
    }
    entry->name = name;
    entry->stmt = stmt;
    entry->is_class = is_class;
    entry->expanded = 0;
    vec_push(table, entry);
  }
  {
    classext_stack_t stack = {{0}, 0};
    for (size_t idx = 0; idx < vec_get_size(table); idx++) {
      classext_entry_t *entry = (classext_entry_t *)vec_get(table, idx);
      if (!entry->is_class || entry->expanded) {
        continue;
      }
      if (classext_expand_rec(ctx, channel, table, &stack, entry) != 0) {
        result = -1;
        break;
      }
    }
  }
cleanup:
  for (size_t idx = 0; idx < vec_get_size(table); idx++) {
    classext_entry_t *entry = (classext_entry_t *)vec_get(table, idx);
    char *name = entry->name;
    allocator_free(channel, (void **)&name);
    classext_entry_t *freed = entry;
    allocator_free(channel, (void **)&freed);
  }
  delete_vec(&table);
  return result;
}

/* ---- ②d class 四钩子默认合成（#410，delta-spec §5.16.1-3/4/5）----
   合成 loc 借类名 loc + synthetic 标记（类推 T1 合成 loc 先例，
   delta-design §7-1 落地）；合成标识/符号/关键字叶文本投
   mount_arena（sema_ident_leaf 同协议），节点本体走调用方通道。 */

static void synth_loc(node_t *node, const location_t *ref) {
  location_t loc = *ref;
  location_mark_synthetic(&loc);
  node_set_location(node, &loc);
}

/* 合成符号叶（CLUX_NODE_SYMBOL）：与 parser 产符号同构，供 keyword/
   运算符/内建名槽（unparse 按区间原文输出）。 */
static node_t *symbol_leaf(pipe_ctx_t *ctx,
                           allocator_t *channel,
                           const char *text,
                           const location_t *ref) {
  size_t len = strlen(text);
  pass_arena_t *text_arena = (ctx->sema && ctx->sema->mount_arena)
                                 ? ctx->sema->mount_arena
                                 : ctx->arena;
  char *owned = (char *)pass_arena_alloc(text_arena, len + 1);
  node_t *node = owned ? create_node(channel, CLUX_NODE_SYMBOL) : NULL;
  if (!owned || !node) {
    if (node) {
      delete_node(&node);
    }
    return NULL;
  }
  memcpy(owned, text, len + 1);
  location_t loc = *ref;
  loc.begin.offset = owned;
  loc.end.offset = owned + len;
  location_mark_synthetic(&loc);
  node_set_location(node, &loc);
  return node;
}

/* 前缀指针类型 *name（EXPR_BINARY：left=NULL 前缀形态）。节点 loc 须
   完整跨越合成文本 "*name"（文本投 mount_arena，symbol_leaf 同协议
   ）——TYPE 槽 loc 原文是消费面判据（raii_param_is_ptr 首字符判指针形
   态、unparse 按区间原文输出），借类名 loc 会让文本退化为裸类名。 */
static node_t *classhook_ptr_type(pipe_ctx_t *ctx,
                                  allocator_t *channel,
                                  const char *name,
                                  const location_t *ref) {
  node_t *sym = symbol_leaf(ctx, channel, "*", ref);
  node_t *inner = sym ? sema_ident_leaf(ctx, channel, name, ref) : NULL;
  node_t *binary = inner ? create_binary_node(channel) : NULL;
  if (!binary) {
    return NULL;
  }
  size_t len = strlen(name);
  pass_arena_t *text_arena = (ctx->sema && ctx->sema->mount_arena)
                                 ? ctx->sema->mount_arena
                                 : ctx->arena;
  char *owned = (char *)pass_arena_alloc(text_arena, len + 2);
  if (!owned) {
    return NULL;
  }
  owned[0] = '*';
  memcpy(owned + 1, name, len + 1);
  location_t loc = *ref;
  loc.begin.offset = owned;
  loc.end.offset = owned + len + 1;
  location_mark_synthetic(&loc);
  node_set_location(binary, &loc);
  binary_node_set_left(binary, NULL);
  binary_node_set_symbol(binary, sym);
  binary_node_set_right(binary, inner);
  return binary;
}

/* *out name（义务通道中缀限定符链：* → out → name，US202612150001
   M1-2/R1）：构造钩子合成 self 的 TYPE 槽形态——__init__/__init_copy__
   构造目标无旧值可析构，self 语义是"指向未初始化 T 的义务通道"
   （*out T）。AST 形态与 parser 产 *out T 同构（* 外层包 out 前缀内层，
   typecheck_type/unparse 同款感知）。外层节点 loc 完整跨越合成文本
   "*out name"（消费面按结构+首字符 '*' 识别：raii_param_is_ptr /
   flowcheck_hook_frame_info），文本投 mount_arena 同协议。 */
static node_t *classhook_out_ptr_type(pipe_ctx_t *ctx,
                                      allocator_t *channel,
                                      const char *name,
                                      const location_t *ref) {
  node_t *out_sym = symbol_leaf(ctx, channel, "out", ref);
  node_t *name_leaf = out_sym ? sema_ident_leaf(ctx, channel, name, ref) : NULL;
  node_t *out_binary =
      (out_sym && name_leaf) ? create_binary_node(channel) : NULL;
  node_t *star_sym = out_binary ? symbol_leaf(ctx, channel, "*", ref) : NULL;
  node_t *binary = star_sym ? create_binary_node(channel) : NULL;
  if (!binary) {
    return NULL;
  }
  size_t len = strlen(name);
  pass_arena_t *text_arena = (ctx->sema && ctx->sema->mount_arena)
                                 ? ctx->sema->mount_arena
                                 : ctx->arena;
  char *owned = (char *)pass_arena_alloc(text_arena, len + 6);
  if (!owned) {
    return NULL;
  }
  memcpy(owned, "*out ", 5);
  memcpy(owned + 5, name, len + 1);
  location_t loc = *ref;
  loc.begin.offset = owned;
  loc.end.offset = owned + len + 5;
  location_mark_synthetic(&loc);
  node_set_location(out_binary, &loc);
  binary_node_set_left(out_binary, NULL);
  binary_node_set_symbol(out_binary, out_sym);
  binary_node_set_right(out_binary, name_leaf);
  node_set_location(binary, &loc);
  binary_node_set_left(binary, NULL);
  binary_node_set_symbol(binary, star_sym);
  binary_node_set_right(binary, out_binary);
  return binary;
}

/* <base>.<field> 成员访问（EXPR_BINARY "."；base/field 每次新建叶，
   节点不可复挂）。 */
static node_t *classhook_member_of(pipe_ctx_t *ctx,
                                   allocator_t *channel,
                                   const char *base,
                                   const char *field,
                                   const location_t *ref) {
  node_t *base_ident = sema_ident_leaf(ctx, channel, base, ref);
  node_t *field_ident =
      base_ident ? sema_ident_leaf(ctx, channel, field, ref) : NULL;
  node_t *sym = field_ident ? symbol_leaf(ctx, channel, ".", ref) : NULL;
  node_t *binary = sym ? create_binary_node(channel) : NULL;
  if (!binary) {
    return NULL;
  }
  synth_loc(binary, ref);
  binary_node_set_left(binary, base_ident);
  binary_node_set_symbol(binary, sym);
  binary_node_set_right(binary, field_ident);
  return binary;
}

/* STMT_EXPR(EXPR_EXPR_ASSIGN)：left = value 语句。value 借用（调用方
   新建，所有权移交 assign 节点）。 */
static node_t *classhook_assign_stmt(pipe_ctx_t *ctx,
                                     allocator_t *channel,
                                     node_t *left,
                                     node_t *value,
                                     const location_t *ref) {
  node_t *sym = symbol_leaf(ctx, channel, "=", ref);
  node_t *assign = sym ? create_assign_node(channel) : NULL;
  node_t *wrap = assign ? create_stmt_expr_node(channel) : NULL;
  if (!wrap) {
    return NULL;
  }
  synth_loc(assign, ref);
  assign_node_set_left(assign, left);
  assign_node_set_symbol(assign, sym);
  assign_node_set_value(assign, value);
  synth_loc(wrap, ref);
  stmt_expr_node_set_expr(wrap, assign);
  return wrap;
}

/* STMT_EXPR(EXPR_BUILTIN)：#dispose(<target>) 语句（NAME 槽存去 '#'
   名，与 parser/raii 同构）。target 借用（所有权移交 builtin 节点）。 */
static node_t *classhook_dispose_stmt(pipe_ctx_t *ctx,
                                      allocator_t *channel,
                                      node_t *target,
                                      const location_t *ref) {
  node_t *sym = symbol_leaf(ctx, channel, "dispose", ref);
  node_t *builtin = sym ? create_builtin_node(channel) : NULL;
  node_t *wrap = builtin ? create_stmt_expr_node(channel) : NULL;
  if (!wrap) {
    return NULL;
  }
  synth_loc(builtin, ref);
  builtin_node_set_name(builtin, sym);
  builtin_node_add_arg(builtin, target);
  synth_loc(wrap, ref);
  stmt_expr_node_set_expr(wrap, builtin);
  return wrap;
}

/* class 值字段判定表项：本模块顶层类名 + 是否带泛型（泛型类无值
   形态，不参与字段递归判定）。 */
typedef struct classhook_class_s {
  char *name;
  int has_generics;
} classhook_class_t;

/* 字段成员类型节点：仅 FIELD 形态（字段必无 var 关键字，`x: i32;`）。 */
static node_t *classhook_field_type(node_t *member) {
  if (!member || node_get_kind(member) != CLUX_NODE_FIELD) {
    return NULL;
  }
  return field_node_get_type(member);
}

/* 简单名命中非泛型类表 → class 值字段（dispose 递归候选）；
   其余形态（指针/复合/泛型类实例等）不作递归判定。 */
static int classhook_is_class_value(allocator_t *channel,
                                    vec_t *table,
                                    node_t *type_node) {
  if (!type_node || node_get_kind(type_node) != CLUX_NODE_LITERAL_IDENTIFIER) {
    return 0;
  }
  char *text = classext_name_text(channel, type_node);
  if (!text) {
    return 0;
  }
  int hit = 0;
  for (size_t idx = 0; idx < vec_get_size(table); idx++) {
    classhook_class_t *entry = (classhook_class_t *)vec_get(table, idx);
    if (!entry->has_generics && strcmp(entry->name, text) == 0) {
      hit = 1;
      break;
    }
  }
  allocator_free(channel, (void **)&text);
  return hit;
}

/* 显式钩子判定：BODY 成员中 STMT_FUNC 的声明名与 hook 同名即显式
   （②c 迁入的继承方法已在此列——继承钩子按显式覆盖合成）。 */
static int
classhook_is_explicit(allocator_t *channel, node_t *members, const char *hook) {
  size_t count = class_members_node_get_member_count(members);
  for (size_t idx = 0; idx < count; idx++) {
    node_t *wrapper = class_members_node_get_member(members, idx);
    node_t *member = wrapper ? class_member_node_get_member(wrapper) : NULL;
    if (!member || node_get_kind(member) != CLUX_NODE_STMT_FUNC) {
      continue;
    }
    node_t *decl = stmt_func_node_get_func_decl(member);
    node_t *name_node = decl ? func_decl_node_get_name(decl) : NULL;
    char *text = classext_name_text(channel, name_node);
    if (!text) {
      continue;
    }
    int hit = strcmp(text, hook) == 0;
    allocator_free(channel, (void **)&text);
    if (hit) {
      return 1;
    }
  }
  return 0;
}

/* D4 #3（US202612180001）：显式钩子（用户手写/②c 继承迁入）保活打标
   ——install 段 sweep 已附 orig，此处仅补 keep；返回 0 成功 / -1 打标
   OOM（decl 组装完整但标记缺失，视作合成失败）。 */
static int classhook_mark_explicit_hook(allocator_t *channel,
                                        node_t *members,
                                        const char *hook) {
  size_t count = class_members_node_get_member_count(members);
  for (size_t idx = 0; idx < count; idx++) {
    node_t *wrapper = class_members_node_get_member(members, idx);
    node_t *member = wrapper ? class_member_node_get_member(wrapper) : NULL;
    if (!member || node_get_kind(member) != CLUX_NODE_STMT_FUNC) {
      continue;
    }
    node_t *decl = stmt_func_node_get_func_decl(member);
    node_t *name_node = decl ? func_decl_node_get_name(decl) : NULL;
    char *text = classext_name_text(channel, name_node);
    if (!text) {
      continue;
    }
    int hit = strcmp(text, hook) == 0;
    allocator_free(channel, (void **)&text);
    if (hit) {
      return sema_marker_mark_keep(channel, decl);
    }
  }
  return 0;
}

/* 义务通道类型形态判定（批D 门禁；US202612150001 M1-2/R1 改判）：
   TYPE 槽中缀限定符链 *→out（* 外层包 out 前缀内层，右无操作数形态，
   symbol 叶 loc 全等匹配，与 parser 产 *out T 同构）。 */
static int type_is_out_ptr(node_t *ptype) {
  if (!ptype || node_get_kind(ptype) != CLUX_NODE_EXPR_BINARY ||
      binary_node_get_left(ptype)) {
    return 0;
  }
  node_t *ssym = binary_node_get_symbol(ptype);
  if (!ssym || !location_is(node_get_location(ssym), "*")) {
    return 0;
  }
  node_t *inner = binary_node_get_right(ptype);
  if (!inner || node_get_kind(inner) != CLUX_NODE_EXPR_BINARY ||
      binary_node_get_left(inner)) {
    return 0;
  }
  node_t *star = binary_node_get_symbol(inner);
  return star && location_is(node_get_location(star), "out");
}

/* 批D 门禁（2026-12-09 裁决）：构造钩子 self 强制 out *T。__init__/
   __init_copy__ 显式声明的首参 TYPE 槽须为义务通道形态——源级 *T
   self 拒绝并给迁移引导（沿 #419 模式）；__assign__/__dispose__ 保持
   *T 不在本列。在 ②c extends 迁移之前的原始声明体上扫描（迁移是深
   克隆带原 loc，事后扫描继承副本会双报）。违例即报错并中断（快速
   失败，一次一条）。 */
int classhook_gate_ctors(pipe_ctx_t *ctx,
                         allocator_t *channel,
                         node_t *tree_in) {
  static const char *const k_ctors[2] = {"__init__", "__init_copy__"};
  vec_t *top = node_get_children(tree_in);
  for (size_t idx = 0; idx < vec_get_size(top); idx++) {
    node_t *stmt = (node_t *)vec_get(top, idx);
    if (!stmt || node_get_kind(stmt) != CLUX_NODE_STMT_CLASS) {
      continue;
    }
    node_t *decl = stmt_class_node_get_class_decl(stmt);
    node_t *members = decl ? class_decl_node_get_body(decl) : NULL;
    if (!members) {
      continue; /* 前向声明壳无体 */
    }
    char *class_name =
        classext_name_text(channel, class_decl_node_get_name(decl));
    if (!class_name) {
      continue;
    }
    size_t count = class_members_node_get_member_count(members);
    for (size_t m = 0; m < count; m++) {
      node_t *wrapper = class_members_node_get_member(members, m);
      node_t *member = wrapper ? class_member_node_get_member(wrapper) : NULL;
      if (!member || node_get_kind(member) != CLUX_NODE_STMT_FUNC) {
        continue;
      }
      node_t *fdecl = stmt_func_node_get_func_decl(member);
      char *mname = classext_name_text(
          channel, fdecl ? func_decl_node_get_name(fdecl) : NULL);
      if (!mname) {
        continue;
      }
      const char *hook_hit = strcmp(mname, k_ctors[0]) == 0   ? k_ctors[0]
                             : strcmp(mname, k_ctors[1]) == 0 ? k_ctors[1]
                                                              : NULL;
      allocator_free(channel, (void **)&mname);
      if (!hook_hit) {
        continue;
      }
      node_t *params = func_decl_node_get_params(fdecl);
      node_t *param0 = params && func_params_node_get_param_count(params) > 0
                           ? func_params_node_get_param(params, 0)
                           : NULL;
      node_t *ptype = param0 ? func_param_node_get_type(param0) : NULL;
      if (type_is_out_ptr(ptype)) {
        continue;
      }
      const location_t *loc =
          ptype ? node_get_location(ptype)
                : node_get_location(param0 ? func_param_node_get_name(param0)
                                           : func_decl_node_get_name(fdecl));
      clux_context_diag(ctx->engine,
                        CLUX_DIAG_ERROR,
                        loc,
                        "constructor hook '%s' of class '%s' must take a "
                        "'*out %s' self parameter (construction target is "
                        "uninitialized; write 'self: *out %s')",
                        hook_hit,
                        class_name,
                        class_name,
                        class_name);
      allocator_free(channel, (void **)&class_name);
      return -1;
    }
    allocator_free(channel, (void **)&class_name);
  }
  return 0;
}

/* 四钩子合成模式（体语句与参数表差异见 classhook_synth_method）。 */
enum {
  PA_HOOK_INIT = 0,
  PA_HOOK_COPY,
  PA_HOOK_ASSIGN,
  PA_HOOK_DISPOSE,
  PA_HOOK_COUNT,
};

/* 合成单个钩子方法（STMT_FUNC + EXPR_FUNC_DECL，desugar desugar_synth_defer
   逐槽协议）：
   - __init__：全字段按声明序作参数（类型深克隆；无类型容错字段跳过
     ——无签名可合成）+ 逐字段 self.f = f；
   - __init_copy__/__assign__：self/o 双参，体 = 逐字段 self.f = o.f
     （全非 class 字段即 memcpy 等价的源头折算，class 字段递归交
     生命周期通道分流承接）；
   - __dispose__：仅 class 值字段 #dispose(self.f)，全非 class 字段
     退化空体。返回 STMT_FUNC（调用方包装 CLASS_MEMBER 入 BODY 尾）。 */
static node_t *classhook_synth_method(pipe_ctx_t *ctx,
                                      allocator_t *channel,
                                      int mode,
                                      const char *hook_name,
                                      const char *class_name,
                                      node_t *members,
                                      vec_t *table,
                                      const location_t *ref) {
  node_t *keyword = symbol_leaf(ctx, channel, "func", ref);
  node_t *name_node =
      keyword ? sema_ident_leaf(ctx, channel, hook_name, ref) : NULL;
  node_t *decl = name_node ? create_func_decl_node(channel) : NULL;
  node_t *self_name = decl ? sema_ident_leaf(ctx, channel, "self", ref) : NULL;
  /* 批D 裁决（2026-12-09）：构造系（INIT/COPY）self 强制义务通道
     out *T——目标未初始化，字段级 TDZ 由帧机制按签名承载；改写系
     （ASSIGN/DISPOSE）读改写/先读后析构语义与"写前禁读"矛盾，
     self 保持 *T。 */
  node_t *self_ptr =
      self_name ? (mode == PA_HOOK_INIT || mode == PA_HOOK_COPY
                       ? classhook_out_ptr_type(ctx, channel, class_name, ref)
                       : classhook_ptr_type(ctx, channel, class_name, ref))
                : NULL;
  node_t *self_param = self_ptr ? create_func_param_node(channel) : NULL;
  node_t *params = self_param ? create_func_params_node(channel) : NULL;
  node_t *ret = params ? sema_ident_leaf(ctx, channel, "void", ref) : NULL;
  node_t *body = ret ? create_stmt_block_node(channel) : NULL;
  node_t *stmt = body ? create_stmt_func_node(channel) : NULL;
  if (!stmt) {
    return NULL;
  }
  synth_loc(decl, ref);
  func_decl_node_set_keyword(decl, keyword);
  func_decl_node_set_name(decl, name_node);
  func_decl_node_set_generics(decl, NULL); /* 合成体非泛型 */
  func_decl_node_set_captures(decl, NULL);
  func_param_node_set_name(self_param, self_name);
  func_param_node_set_type(self_param, self_ptr);
  func_params_node_add_param(params, self_param);
  func_decl_node_set_params(decl, params);
  func_decl_node_set_return(decl, ret);
  func_decl_node_set_body(decl, body);
  /* D4 #3（US202612180001）：classhook 合成体在 install 段 sweep 之后
     产树（表位 4 晚于段层），orig/keep 均须本点显式打标。 */
  if (sema_marker_attach_orig_name(channel, decl) != 0 ||
      sema_marker_mark_keep(channel, decl) != 0) {
    return NULL;
  }
  synth_loc(stmt, ref);
  stmt_func_node_set_func_decl(stmt, decl);
  stmt_func_node_set_export(stmt, NULL);
  stmt_func_node_set_comptime(stmt, NULL);
  if (mode == PA_HOOK_COPY || mode == PA_HOOK_ASSIGN) {
    node_t *other_name = sema_ident_leaf(ctx, channel, "o", ref);
    node_t *other_ptr =
        other_name ? classhook_ptr_type(ctx, channel, class_name, ref) : NULL;
    node_t *other_param = other_ptr ? create_func_param_node(channel) : NULL;
    if (!other_param) {
      return NULL;
    }
    func_param_node_set_name(other_param, other_name);
    func_param_node_set_type(other_param, other_ptr);
    func_params_node_add_param(params, other_param);
  }
  /* 逐字段体语句按声明序（成员名经 channel 文本即取即释）。 */
  size_t count = class_members_node_get_member_count(members);
  for (size_t idx = 0; idx < count; idx++) {
    node_t *wrapper = class_members_node_get_member(members, idx);
    node_t *member = wrapper ? class_member_node_get_member(wrapper) : NULL;
    if (!member || node_get_kind(member) != CLUX_NODE_FIELD) {
      continue; /* 仅字段（FIELD）：属性（STMT_VAR）是类型命名空间成员
                   不占实例布局，方法/嵌入/先合成的钩子成员同不入体 */
    }
    char *field_text =
        classext_name_text(channel, classext_member_name(member));
    if (!field_text) {
      continue; /* 匿名字段容错跳过 */
    }
    node_t *field_type = classhook_field_type(member);
    int synth_line =
        0; /* 本次字段是否应产体语句（DISPOSE 非 class 字段豁免） */
    node_t *line = NULL;
    if (mode == PA_HOOK_INIT) {
      if (field_type) {
        node_t *pname = sema_ident_leaf(ctx, channel, field_text, ref);
        node_t *ptype = pname ? solidify_clone_tree(channel, field_type) : NULL;
        node_t *param = ptype ? create_func_param_node(channel) : NULL;
        node_t *target =
            param ? sema_ident_leaf(ctx, channel, field_text, ref) : NULL;
        node_t *left =
            target ? classhook_member_of(ctx, channel, "self", field_text, ref)
                   : NULL;
        line = left ? classhook_assign_stmt(ctx, channel, left, target, ref)
                    : NULL;
        if (!line) {
          allocator_free(channel, (void **)&field_text);
          return NULL;
        }
        func_param_node_set_name(param, pname);
        func_param_node_set_type(param, ptype);
        func_params_node_add_param(params, param);
        synth_line = 1;
      }
    } else if (mode == PA_HOOK_COPY || mode == PA_HOOK_ASSIGN) {
      node_t *left = classhook_member_of(ctx, channel, "self", field_text, ref);
      node_t *value =
          left ? classhook_member_of(ctx, channel, "o", field_text, ref) : NULL;
      line =
          value ? classhook_assign_stmt(ctx, channel, left, value, ref) : NULL;
      synth_line = 1;
    } else if (mode == PA_HOOK_DISPOSE && field_type &&
               classhook_is_class_value(channel, table, field_type)) {
      node_t *target =
          classhook_member_of(ctx, channel, "self", field_text, ref);
      line = target ? classhook_dispose_stmt(ctx, channel, target, ref) : NULL;
      synth_line = 1;
    }
    allocator_free(channel, (void **)&field_text);
    if (synth_line && !line) {
      return NULL;
    }
    if (line) {
      stmt_block_node_add_stmt(body, line);
    }
  }
  return stmt;
}

/* ②d 驱动：顶层类名表一次预收集（class 值字段判定）→ 逐非泛型带体
   class 补缺失钩子（显式覆盖，含 ②c 迁入的继承方法），合成成员追加
   BODY 尾（声明序即合成序：__init__ → __init_copy__ → __assign__ →
   __dispose__）。 */
int classhook_synth(pipe_ctx_t *ctx, allocator_t *channel, node_t *tree_in) {
  vec_t *table = create_vec(channel);
  if (!table) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return -1;
  }
  int result = 0;
  vec_t *top = node_get_children(tree_in);
  static const char *const k_hook_names[PA_HOOK_COUNT] = {
      "__init__", "__init_copy__", "__assign__", "__dispose__"};
  for (size_t idx = 0; idx < vec_get_size(top); idx++) {
    node_t *stmt = (node_t *)vec_get(top, idx);
    if (!stmt || node_get_kind(stmt) != CLUX_NODE_STMT_CLASS) {
      continue;
    }
    node_t *decl = stmt_class_node_get_class_decl(stmt);
    char *name = classext_name_text(
        channel, decl ? class_decl_node_get_name(decl) : NULL);
    if (!name) {
      continue;
    }
    classhook_class_t *entry = allocator_alloc(channel, sizeof *entry);
    if (!entry) {
      allocator_free(channel, (void **)&name);
      clux_context_diag(
          ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
      result = -1;
      goto cleanup;
    }
    entry->name = name;
    entry->has_generics = decl && class_decl_node_get_generics(decl) != NULL;
    vec_push(table, entry);
  }
  for (size_t idx = 0; idx < vec_get_size(top) && result == 0; idx++) {
    node_t *stmt = (node_t *)vec_get(top, idx);
    if (!stmt || node_get_kind(stmt) != CLUX_NODE_STMT_CLASS) {
      continue;
    }
    node_t *decl = stmt_class_node_get_class_decl(stmt);
    if (!decl || class_decl_node_get_generics(decl)) {
      continue; /* 泛型类实例体合成留后续批次 */
    }
    node_t *members = class_decl_node_get_body(decl);
    if (!members) {
      continue; /* 前向声明壳无体可合成 */
    }
    char *name = classext_name_text(channel, class_decl_node_get_name(decl));
    if (!name) {
      continue;
    }
    /* 合成 loc 借类名 loc（类推 T1 先例）；防御缺 loc 的零值兜底。 */
    location_t fallback_loc = {0};
    const location_t *ref = node_get_location(class_decl_node_get_name(decl));
    if (!ref) {
      ref = &fallback_loc;
    }
    for (int mode = 0; mode < PA_HOOK_COUNT && result == 0; mode++) {
      if (classhook_is_explicit(channel, members, k_hook_names[mode])) {
        if (classhook_mark_explicit_hook(
                channel, members, k_hook_names[mode]) != 0) {
          result = -1;
          break;
        }
        continue;
      }
      node_t *method = classhook_synth_method(
          ctx, channel, mode, k_hook_names[mode], name, members, table, ref);
      node_t *wrapper = method ? create_class_member_node(channel) : NULL;
      if (!wrapper) {
        clux_context_diag(
            ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
        result = -1;
        break;
      }
      synth_loc(wrapper, ref);
      class_member_node_set_pub(wrapper, NULL); /* 私有：钩子不外露 */
      class_member_node_set_member(wrapper, method);
      class_members_node_add_member(members, wrapper);
    }
    allocator_free(channel, (void **)&name);
  }
cleanup:
  for (size_t idx = 0; idx < vec_get_size(table); idx++) {
    classhook_class_t *entry = (classhook_class_t *)vec_get(table, idx);
    char *name = entry->name;
    allocator_free(channel, (void **)&name);
    classhook_class_t *freed = entry;
    allocator_free(channel, (void **)&freed);
  }
  delete_vec(&table);
  return result;
}

/* ---- 步骤②e：class 内部类型/属性平铺展开（#421q 退化第一步） ---- */

/* class 非方法成员条目：STMT_TYPE/STMT_VAR 平铺对象。origin/synth 均
   channel 持有（synth 专占；used 冲突域登记的是 synth 的独立拷贝，
   pass_synth_name 产物拷回 channel 统一所有权）；wrapper/owner/idx
   收集期记录（收集后至平铺前树结构不动，下标稳定）。 */
typedef struct classflat_member_s {
  char *origin;    /* 成员源名（channel 持有） */
  char *synth;     /* 模块级合成名 C$T/C$x（channel 持有，与 used 共享） */
  node_t *stmt;    /* 平铺对象（类体借用，平铺后归顶层） */
  node_t *wrapper; /* CLASS_MEMBER 包装壳借用（pub 随壳转 EXPORT） */
  size_t idx;      /* 包装壳在类体 children 中的下标 */
  int is_var;      /* 1=属性（值空间），0=内部类型（类型空间） */
} classflat_member_t;

/* 平铺类条目：收集序 = top_idx 升序 = 倒序平铺处理的依据（后位插入
   不影响前位下标）；members 收集序 = 类体声明序 = 平铺后模块级序。 */
typedef struct classflat_class_s {
  char *name;   /* 类名文本（channel 持有） */
  node_t *stmt; /* 宿主 class 语句借用 */
  size_t top_idx;
  vec_t *members; /* classflat_member_t* */
} classflat_class_t;

typedef struct classflat_env_s {
  pipe_ctx_t *ctx;
  allocator_t *channel;
  vec_t *classes; /* classflat_class_t*（收集序 = top_idx 升序） */
  vec_t *used;    /* char* 模块名 + 已用合成名（channel 持有） */
  int failed;
} classflat_env_t;

/* 冲突域查名：raw 文本比较（含 $ 物化实例名 / 先前合成名）。 */
static int classflat_name_used(classflat_env_t *env, const char *text) {
  for (size_t idx = 0; idx < vec_get_size(env->used); idx++) {
    if (strcmp((const char *)vec_get(env->used, idx), text) == 0) {
      return 1;
    }
  }
  return 0;
}

/* 类名查表（同名前向声明壳共享首条有 body 条目的成员表）。 */
static classflat_class_t *classflat_class_lookup(classflat_env_t *env,
                                                 const char *name) {
  for (size_t idx = 0; idx < vec_get_size(env->classes); idx++) {
    classflat_class_t *entry = (classflat_class_t *)vec_get(env->classes, idx);
    if (strcmp(entry->name, name) == 0) {
      return entry;
    }
  }
  return NULL;
}

/* 统一子级扫描的语句边界：子级为语句/成员容器走语句递归，其余槽走值
   位置表达式（显式类型槽的再入幂等——改写产物名含 $ 不再匹配）。 */
static int classflat_is_stmt_child(node_kind_t kind) {
  switch (kind) {
  case CLUX_NODE_STMT_BLOCK:
  case CLUX_NODE_STMT_EXPR:
  case CLUX_NODE_STMT_RETURN:
  case CLUX_NODE_STMT_EMPTY:
  case CLUX_NODE_STMT_BREAK:
  case CLUX_NODE_STMT_CONTINUE:
  case CLUX_NODE_STMT_DEFER:
  case CLUX_NODE_STMT_IF:
  case CLUX_NODE_STMT_COMPTIME_IF:
  case CLUX_NODE_STMT_WHILE:
  case CLUX_NODE_STMT_FOR:
  case CLUX_NODE_STMT_FOREACH:
  case CLUX_NODE_STMT_COMPTIME_FOREACH:
  case CLUX_NODE_STMT_DO_WHILE:
  case CLUX_NODE_STMT_SWITCH:
  case CLUX_NODE_SWITCH_BRANCHES:
  case CLUX_NODE_SWITCH_BRANCH:
  case CLUX_NODE_SWITCH_PATTERNS:
  case CLUX_NODE_STMT_FUNC:
  case CLUX_NODE_STMT_VAR:
  case CLUX_NODE_STMT_TYPE:
  case CLUX_NODE_STMT_ENUM:
  case CLUX_NODE_STMT_UNION:
  case CLUX_NODE_STMT_STRUCT:
  case CLUX_NODE_STMT_CLASS:
  case CLUX_NODE_STMT_BITFIELD:
  case CLUX_NODE_STMT_TEST:
  case CLUX_NODE_STMT_STATIC_ASSERT:
  case CLUX_NODE_STMT_ASSERT:
  case CLUX_NODE_STMT_INTERFACE:
  case CLUX_NODE_CLASS_MEMBER:
  case CLUX_NODE_FIELD:
  case CLUX_NODE_STRUCT_EMBED:
    return 1;
  default:
    return 0; /* import/extern 系与表达式形态走值位置通道 */
  }
}

static node_t *
classflat_type(classflat_env_t *env, vec_t *members, node_t *node);
static node_t *
classflat_expr(classflat_env_t *env, vec_t *members, node_t *node);
static int classflat_stmt(classflat_env_t *env, vec_t *members, node_t *stmt);

/* 换叶收口：rep 写回槽位后释放被替换的旧节点（②e 整体换叶产生脱离
   树的旧子树——golden 普通分配器通道须显式释放防泄漏；正式管线
   arena 通道 free no-op）。rep 为新建合成名叶，与旧节点零共享。 */
static void classflat_swap_child(node_t *parent, size_t slot, node_t *rep) {
  if (!rep) {
    return;
  }
  node_t *old = node_get_child(parent, slot);
  node_set_child(parent, slot, rep);
  delete_node(&old);
}

/* 槽位类型位置改写：替换叶写回槽位，其余保持。 */
static void classflat_slot_type(classflat_env_t *env,
                                vec_t *members,
                                node_t *parent,
                                size_t slot) {
  node_t *rep = classflat_type(env, members, node_get_child(parent, slot));
  classflat_swap_child(parent, slot, rep);
}

/* 槽位值位置改写。 */
static void classflat_slot_expr(classflat_env_t *env,
                                vec_t *members,
                                node_t *parent,
                                size_t slot) {
  node_t *rep = classflat_expr(env, members, node_get_child(parent, slot));
  classflat_swap_child(parent, slot, rep);
}

/* 泛型参数表：TYPE/CONSTRAINT 类型位置 + DEFAULT 值位置（rest 跳过）。
   被平铺的类内泛型成员/方法签名引用同类内部类型在此改写。 */
static int
classflat_generics(classflat_env_t *env, vec_t *members, node_t *generics) {
  if (!generics) {
    return 0;
  }
  vec_t *children = node_get_children(generics);
  for (size_t idx = 0; children && idx < vec_get_size(children); idx++) {
    node_t *param = (node_t *)vec_get(children, idx);
    if (!param || node_get_kind(param) != CLUX_NODE_GENERIC_PARAM) {
      continue;
    }
    node_t *rep =
        classflat_type(env, members, generic_param_node_get_type(param));
    if (rep) {
      node_t *old = generic_param_node_get_type(param);
      generic_param_node_set_type(param, rep);
      delete_node(&old);
    }
    rep =
        classflat_type(env, members, generic_param_node_get_constraint(param));
    if (rep) {
      node_t *old = generic_param_node_get_constraint(param);
      generic_param_node_set_constraint(param, rep);
      delete_node(&old);
    }
    rep = classflat_expr(env, members, generic_param_node_get_default(param));
    if (rep) {
      classflat_swap_child(param, CLUX_GENERIC_PARAM_DEFAULT, rep);
    }
  }
  return env->failed ? -1 : 0;
}

/* 形参列表：TYPE 类型位置 + DEFAULT 值位置（跳过 NAME），镜像
   mnt_params 槽布局。 */
static void
classflat_params(classflat_env_t *env, vec_t *members, node_t *params) {
  if (!params || node_get_kind(params) != CLUX_NODE_FUNC_PARAMS) {
    return;
  }
  size_t count = func_params_node_get_param_count(params);
  for (size_t idx = 0; idx < count; idx++) {
    node_t *param = func_params_node_get_param(params, idx);
    if (!param || node_get_kind(param) != CLUX_NODE_FUNC_PARAM) {
      continue;
    }
    node_t *rep = classflat_type(env, members, func_param_node_get_type(param));
    if (rep) {
      node_t *old = func_param_node_get_type(param);
      func_param_node_set_type(param, rep);
      delete_node(&old);
    }
    node_t *dflt =
        classflat_expr(env, members, func_param_node_get_default(param));
    if (dflt) {
      classflat_swap_child(param, CLUX_FUNC_PARAM_DEFAULT, dflt);
    }
  }
}

/* 捕获表类型槽（FUNC_CAPTURE 逐个 TYPE；FUNC_PARAMS 容错形态与
   mount/flowcheck 同构展开）。 */
static void classflat_capture_types(classflat_env_t *env,
                                    vec_t *members,
                                    node_t *captures) {
  if (!captures) {
    return;
  }
  vec_t *children = node_get_children(captures);
  for (size_t idx = 0; children && idx < vec_get_size(children); idx++) {
    node_t *child = (node_t *)vec_get(children, idx);
    if (!child) {
      continue;
    }
    if (node_get_kind(child) == CLUX_NODE_FUNC_CAPTURE) {
      node_t *rep =
          classflat_type(env, members, func_capture_node_get_type(child));
      if (rep) {
        node_t *old = func_capture_node_get_type(child);
        func_capture_node_set_type(child, rep);
        delete_node(&old);
      }
    } else if (node_get_kind(child) == CLUX_NODE_FUNC_PARAMS) {
      classflat_params(env, members, child);
    }
  }
}

/* 限定形态整体替换：C.T / C::T（want_var=0，类型位置）与 C.x / C::x
   （want_var=1，值位置）——left 名叶文本查全局类表、right 名叶文本查
   该类成员表且 is_var 匹配 → 裸合成名叶（binary 整体换叶）；未命中返
   回 NULL 调用方继续槽递归。跨类限定访问（D.T 于 C 体内）同路命中——
   属性是类型命名空间全局值（2026-12-05 裁决）。实例访问 c.x 的 left
   非类名天然不命中；left 为遮蔽了类名的局部变量属病态情形，记文档
   限制。 */
static node_t *
classflat_qualify(classflat_env_t *env, node_t *node, int want_var) {
  if (node_get_kind(node) != CLUX_NODE_EXPR_BINARY) {
    return NULL;
  }
  node_t *symbol = binary_node_get_symbol(node);
  char *op =
      symbol ? location_get(node_get_location(symbol), env->channel) : NULL;
  int member = op && (strcmp(op, ".") == 0 || strcmp(op, "::") == 0);
  allocator_free(env->channel, (void **)&op);
  if (!member) {
    return NULL;
  }
  char *class_text =
      classext_name_text(env->channel, binary_node_get_left(node));
  char *member_text =
      classext_name_text(env->channel, binary_node_get_right(node));
  node_t *rep = NULL;
  if (class_text && member_text) {
    classflat_class_t *entry = classflat_class_lookup(env, class_text);
    if (entry) {
      for (size_t idx = 0; idx < vec_get_size(entry->members) && !rep; idx++) {
        classflat_member_t *slot =
            (classflat_member_t *)vec_get(entry->members, idx);
        if (slot->is_var == want_var &&
            strcmp(slot->origin, member_text) == 0) {
          rep = sema_ident_leaf(env->ctx,
                                env->channel,
                                slot->synth,
                                node_get_location(binary_node_get_right(node)));
          if (!rep) {
            env->failed = 1;
          }
        }
      }
    }
  }
  allocator_free(env->channel, (void **)&class_text);
  allocator_free(env->channel, (void **)&member_text);
  return rep;
}

/* 类型位置遍历（镜像 mnt_type shape 清单 + 改写）：裸名叶命中当前类
   成员表（仅 is_var=0——5.12 规则 1 类型/值命名空间分离，值绑定不遮
   蔽类型位置）；二元先试限定整体替换再槽递归；default 不下降（类型
   位置的其余形态非引用点）。返回替换叶，NULL = 保持。 */
static node_t *
classflat_type(classflat_env_t *env, vec_t *members, node_t *node) {
  if (!node) {
    return NULL;
  }
  switch (node_get_kind(node)) {
  case CLUX_NODE_SYMBOL:
  case CLUX_NODE_LITERAL_IDENTIFIER: {
    if (!members || !sema_is_name_form(node)) {
      return NULL;
    }
    char *text = location_get(node_get_location(node), env->channel);
    if (!text) {
      env->failed = 1;
      return NULL;
    }
    node_t *rep = NULL;
    for (size_t idx = 0; idx < vec_get_size(members) && !rep; idx++) {
      classflat_member_t *slot = (classflat_member_t *)vec_get(members, idx);
      if (!slot->is_var && strcmp(slot->origin, text) == 0) {
        rep = sema_ident_leaf(
            env->ctx, env->channel, slot->synth, node_get_location(node));
        if (!rep) {
          env->failed = 1;
        }
      }
    }
    allocator_free(env->channel, (void **)&text);
    return rep;
  }
  case CLUX_NODE_EXPR_BINARY: {
    node_t *rep = classflat_qualify(env, node, 0);
    if (rep || env->failed) {
      return rep;
    }
    classflat_slot_type(env, members, node, CLUX_EXPR_BINARY_LEFT);
    classflat_slot_type(env, members, node, CLUX_EXPR_BINARY_RIGHT);
    return NULL;
  }
  case CLUX_NODE_EXPR_SUBSCRIPT:
    /* 泛型实例化 T[N]/数组 [N]T 形态（含 TYPE 参数）。 */
    classflat_slot_type(env, members, node, CLUX_EXPR_SUBSCRIPT_BASE);
    {
      size_t count = subscript_node_get_arg_count(node);
      for (size_t idx = 0; idx < count; idx++) {
        node_t *rep =
            classflat_type(env, members, subscript_node_get_arg(node, idx));
        if (rep) {
          classflat_swap_child(node, CLUX_EXPR_SUBSCRIPT_FIRST_ARG + idx, rep);
        }
      }
    }
    return NULL;
  case CLUX_NODE_EXPR_TUPLE: {
    size_t count = tuple_node_get_elem_count(node);
    for (size_t idx = 0; idx < count; idx++) {
      node_t *rep =
          classflat_type(env, members, tuple_node_get_elem(node, idx));
      if (rep) {
        classflat_swap_child(node, idx, rep);
      }
    }
    return NULL;
  }
  case CLUX_NODE_EXPR_GROUP:
    classflat_slot_type(env, members, node, CLUX_EXPR_GROUP_EXPR);
    return NULL;
  case CLUX_NODE_EXPR_FUNC_TYPE:
    classflat_capture_types(env, members, func_type_node_get_captures(node));
    classflat_params(env, members, func_type_node_get_params(node));
    classflat_slot_type(env, members, node, CLUX_EXPR_FUNC_TYPE_RETURN);
    return NULL;
  default:
    return NULL;
  }
}

/* 值位置遍历（镜像 mnt_value 槽布局 + 改写）：叶位置零改写（类属性/内
   部类型的值位置裸名引用——含属性初始化器引用兄弟属性——需完整作用
   域遮蔽分析，留后续批）；限定形态 want_var=1 命中整体替换；成员访问
   二元仅左递归（右侧是字段/成员名非引用点）；CONSTRUCT 的 type 槽走
   类型位置。返回替换叶，NULL = 保持。 */
static node_t *
classflat_expr(classflat_env_t *env, vec_t *members, node_t *node) {
  if (!node) {
    return NULL;
  }
  switch (node_get_kind(node)) {
  case CLUX_NODE_SYMBOL:
  case CLUX_NODE_LITERAL_IDENTIFIER:
    return NULL;
  case CLUX_NODE_EXPR_ASSIGN:
    classflat_slot_expr(env, members, node, CLUX_EXPR_ASSIGN_LEFT);
    classflat_slot_expr(env, members, node, CLUX_EXPR_ASSIGN_VALUE);
    return NULL;
  case CLUX_NODE_EXPR_BINARY: {
    node_t *rep = classflat_qualify(env, node, 1);
    if (rep || env->failed) {
      return rep;
    }
    node_t *symbol = binary_node_get_symbol(node);
    char *op =
        symbol ? location_get(node_get_location(symbol), env->channel) : NULL;
    int member = op && (strcmp(op, ".") == 0 || strcmp(op, "::") == 0);
    allocator_free(env->channel, (void **)&op);
    classflat_slot_expr(env, members, node, CLUX_EXPR_BINARY_LEFT);
    if (!member) {
      classflat_slot_expr(env, members, node, CLUX_EXPR_BINARY_RIGHT);
    }
    return NULL;
  }
  case CLUX_NODE_EXPR_TERNARY:
    classflat_slot_expr(env, members, node, CLUX_EXPR_TERNARY_CONDITION);
    classflat_slot_expr(env, members, node, CLUX_EXPR_TERNARY_THEN);
    classflat_slot_expr(env, members, node, CLUX_EXPR_TERNARY_ELSE);
    return NULL;
  case CLUX_NODE_EXPR_CALL:
    classflat_slot_expr(env, members, node, CLUX_EXPR_CALL_CALLEE);
    {
      size_t count = call_node_get_arg_count(node);
      for (size_t idx = 0; idx < count; idx++) {
        node_t *rep =
            classflat_expr(env, members, call_node_get_arg(node, idx));
        if (rep) {
          classflat_swap_child(node, CLUX_EXPR_CALL_FIRST_ARG + idx, rep);
        }
      }
    }
    return NULL;
  case CLUX_NODE_EXPR_SUBSCRIPT:
    classflat_slot_expr(env, members, node, CLUX_EXPR_SUBSCRIPT_BASE);
    {
      size_t count = subscript_node_get_arg_count(node);
      for (size_t idx = 0; idx < count; idx++) {
        node_t *rep =
            classflat_expr(env, members, subscript_node_get_arg(node, idx));
        if (rep) {
          classflat_swap_child(node, CLUX_EXPR_SUBSCRIPT_FIRST_ARG + idx, rep);
        }
      }
    }
    return NULL;
  case CLUX_NODE_EXPR_SLICE:
    classflat_slot_expr(env, members, node, CLUX_EXPR_SLICE_BASE);
    classflat_slot_expr(env, members, node, CLUX_EXPR_SLICE_LO);
    classflat_slot_expr(env, members, node, CLUX_EXPR_SLICE_HI);
    return NULL;
  case CLUX_NODE_EXPR_GROUP:
    classflat_slot_expr(env, members, node, CLUX_EXPR_GROUP_EXPR);
    return NULL;
  case CLUX_NODE_EXPR_REST:
    classflat_slot_expr(env, members, node, CLUX_EXPR_REST_EXPR);
    return NULL;
  case CLUX_NODE_EXPR_TUPLE: {
    size_t count = tuple_node_get_elem_count(node);
    for (size_t idx = 0; idx < count; idx++) {
      node_t *rep =
          classflat_expr(env, members, tuple_node_get_elem(node, idx));
      if (rep) {
        classflat_swap_child(node, idx, rep);
      }
    }
    return NULL;
  }
  case CLUX_NODE_EXPR_CONSTRUCT: {
    node_t *rep = classflat_type(env, members, construct_node_get_type(node));
    if (rep) {
      node_t *old = construct_node_get_type(node);
      construct_node_set_type(node, rep);
      delete_node(&old);
    }
    size_t count = construct_node_get_elem_count(node);
    for (size_t idx = 0; idx < count; idx++) {
      node_t *elem = construct_node_get_elem(node, idx);
      /* CONSTRUCT_FIELD 的 NAME 是字段名（非引用），只走 VALUE。 */
      if (elem && node_get_kind(elem) == CLUX_NODE_EXPR_CONSTRUCT_FIELD) {
        classflat_slot_expr(
            env, members, elem, CLUX_EXPR_CONSTRUCT_FIELD_VALUE);
      } else {
        node_t *erep = classflat_expr(env, members, elem);
        if (erep) {
          classflat_swap_child(
              node, CLUX_EXPR_CONSTRUCT_FIRST_ELEM + idx, erep);
        }
      }
    }
    return NULL;
  }
  case CLUX_NODE_EXPR_BUILTIN:
    /* NAME 是内建指令名（#typeof 等），非引用。 */
    {
      size_t count = builtin_node_get_arg_count(node);
      for (size_t idx = 0; idx < count; idx++) {
        node_t *rep =
            classflat_expr(env, members, builtin_node_get_arg(node, idx));
        if (rep) {
          classflat_swap_child(node, CLUX_EXPR_BUILTIN_FIRST_ARG + idx, rep);
        }
      }
    }
    return NULL;
  case CLUX_NODE_EXPR_FUNC_DECL: {
    /* 函数值（匿名/STMT_FUNC 的声明本体双路径再入，幂等）：签名类型槽
       + 泛型 + 体走语句通道。 */
    if (classflat_generics(env, members, func_decl_node_get_generics(node)) !=
        0) {
      return NULL;
    }
    classflat_capture_types(env, members, func_decl_node_get_captures(node));
    classflat_params(env, members, func_decl_node_get_params(node));
    classflat_slot_type(env, members, node, CLUX_EXPR_FUNC_DECL_RETURN);
    if (classflat_stmt(env, members, func_decl_node_get_body(node)) != 0) {
      return NULL;
    }
    return NULL;
  }
  case CLUX_NODE_DECORATOR: {
    /* ②e 在 ④ sweep 前，装饰器仍是原始表达式（[[C.x]] 实参可命中
       限定形态）。 */
    vec_t *children = node_get_children(node);
    for (size_t idx = 0; children && idx < vec_get_size(children); idx++) {
      node_t *rep =
          classflat_expr(env, members, (node_t *)vec_get(children, idx));
      if (rep) {
        classflat_swap_child(node, idx, rep);
      }
    }
    return NULL;
  }
  default:
    return NULL;
  }
}

/* 块级类型命名空间遮蔽预扫描：块内 STMT_TYPE/STRUCT/UNION/ENUM/
   BITFIELD/INTERFACE/CLASS 局部声明名命中类成员 origin 的条目从本块
   映射摘除（保守整块遮蔽，声明点前后不细分——病态 use-then-shadow
   报错交 check 层；var/func 名属值命名空间不遮蔽类型位置）。返回本
   块生效映射：无遮蔽时原样返回 members，有遮蔽时新建拷贝（channel，
   元素借用，调用方 delete_vec）。 */
static vec_t *
classflat_block_mask(classflat_env_t *env, vec_t *members, node_t *block) {
  if (!members || vec_get_size(members) == 0) {
    return members;
  }
  vec_t *kids = node_get_children(block);
  int masked_total = 0;
  for (size_t idx = 0; kids && idx < vec_get_size(kids); idx++) {
    node_t *child = (node_t *)vec_get(kids, idx);
    if (!child) {
      continue;
    }
    node_kind_t kind = node_get_kind(child);
    node_t *name_node = NULL;
    if (kind == CLUX_NODE_STMT_TYPE) {
      name_node = stmt_type_node_get_name(child);
    } else if (kind == CLUX_NODE_STMT_CLASS) {
      node_t *decl = stmt_class_node_get_class_decl(child);
      name_node = decl ? class_decl_node_get_name(decl) : NULL;
    } else if (kind == CLUX_NODE_STMT_STRUCT || kind == CLUX_NODE_STMT_UNION ||
               kind == CLUX_NODE_STMT_ENUM ||
               kind == CLUX_NODE_STMT_INTERFACE ||
               kind == CLUX_NODE_STMT_BITFIELD) {
      name_node = sema_stmt_name_node(child);
    } else {
      continue;
    }
    char *text = classext_name_text(env->channel, name_node);
    if (!text) {
      continue;
    }
    for (size_t midx = 0; midx < vec_get_size(members); midx++) {
      classflat_member_t *slot = (classflat_member_t *)vec_get(members, midx);
      if (strcmp(slot->origin, text) == 0) {
        masked_total++;
      }
    }
    allocator_free(env->channel, (void **)&text);
  }
  if (!masked_total) {
    return members;
  }
  /* 第二遍真摘：先收集块内声明名集合，再滤出未遮蔽条目。 */
  vec_t *effective = create_vec(env->channel);
  if (!effective) {
    env->failed = 1;
    return members;
  }
  for (size_t midx = 0; midx < vec_get_size(members); midx++) {
    classflat_member_t *slot = (classflat_member_t *)vec_get(members, midx);
    int masked = 0;
    for (size_t idx = 0; kids && idx < vec_get_size(kids) && !masked; idx++) {
      node_t *child = (node_t *)vec_get(kids, idx);
      if (!child) {
        continue;
      }
      node_kind_t kind = node_get_kind(child);
      node_t *name_node = NULL;
      if (kind == CLUX_NODE_STMT_TYPE) {
        name_node = stmt_type_node_get_name(child);
      } else if (kind == CLUX_NODE_STMT_CLASS) {
        node_t *decl = stmt_class_node_get_class_decl(child);
        name_node = decl ? class_decl_node_get_name(decl) : NULL;
      } else if (kind == CLUX_NODE_STMT_STRUCT ||
                 kind == CLUX_NODE_STMT_UNION || kind == CLUX_NODE_STMT_ENUM ||
                 kind == CLUX_NODE_STMT_INTERFACE ||
                 kind == CLUX_NODE_STMT_BITFIELD) {
        name_node = sema_stmt_name_node(child);
      } else {
        continue;
      }
      char *text = classext_name_text(env->channel, name_node);
      if (text && strcmp(slot->origin, text) == 0) {
        masked = 1;
      }
      allocator_free(env->channel, (void **)&text);
    }
    if (!masked) {
      vec_push(effective, slot);
    }
  }
  return effective;
}

/* 语句遍历：显式类型槽（VAR 的 TYPE / TYPE 的 VALUE / FIELD 的 TYPE /
   EMBED 的 TYPE / FUNC+TYPE 的 GENERICS / CLASS 的 extends+implements）
   走类型位置，body 显式展开（CLASS/STRUCT/UNION 成员递归），随后统一
   子级扫描兜底（控制流条件/返回值/装饰器等值位置 + 嵌套语句块递归）。
   members 为当前词法类的成员表（类体内非 NULL，模块级 NULL——裸名不
   改写，限定形态经全局类表仍可命中）。 */
static int classflat_stmt(classflat_env_t *env, vec_t *members, node_t *stmt) {
  if (!stmt) {
    return 0;
  }
  vec_t *effective = members;
  switch (node_get_kind(stmt)) {
  case CLUX_NODE_STMT_VAR:
    classflat_slot_type(env, members, stmt, CLUX_STMT_VAR_TYPE);
    break;
  case CLUX_NODE_STMT_TYPE:
    classflat_slot_type(env, members, stmt, CLUX_STMT_TYPE_VALUE);
    if (classflat_generics(env, members, stmt_type_node_get_generics(stmt)) !=
        0) {
      return -1;
    }
    break;
  case CLUX_NODE_FIELD:
    classflat_slot_type(env, members, stmt, CLUX_FIELD_TYPE);
    break;
  case CLUX_NODE_STRUCT_EMBED: {
    node_t *rep =
        classflat_type(env, members, struct_embed_node_get_type(stmt));
    if (rep) {
      node_t *old = struct_embed_node_get_type(stmt);
      struct_embed_node_set_type(stmt, rep);
      delete_node(&old);
    }
    break;
  }
  case CLUX_NODE_STMT_FUNC: {
    node_t *decl = stmt_func_node_get_func_decl(stmt);
    node_t *generics = decl ? func_decl_node_get_generics(decl) : NULL;
    if (classflat_generics(env, members, generics) != 0) {
      return -1;
    }
    break;
  }
  case CLUX_NODE_STMT_CLASS: {
    node_t *decl = stmt_class_node_get_class_decl(stmt);
    if (decl) {
      node_t *rep =
          classflat_type(env, members, class_decl_node_get_extends(decl));
      if (rep) {
        node_t *old = class_decl_node_get_extends(decl);
        class_decl_node_set_extends(decl, rep);
        delete_node(&old);
      }
      node_t *impls = class_decl_node_get_implements(decl);
      vec_t *impl_children = impls ? node_get_children(impls) : NULL;
      for (size_t idx = 0; impl_children && idx < vec_get_size(impl_children);
           idx++) {
        node_t *irep =
            classflat_type(env, members, (node_t *)vec_get(impl_children, idx));
        if (irep) {
          classflat_swap_child(impls, idx, irep);
        }
      }
      node_t *body = class_decl_node_get_body(decl);
      vec_t *kids = body ? node_get_children(body) : NULL;
      for (size_t idx = 0; kids && idx < vec_get_size(kids); idx++) {
        node_t *wrapper = (node_t *)vec_get(kids, idx);
        node_t *member =
            (wrapper && node_get_kind(wrapper) == CLUX_NODE_CLASS_MEMBER)
                ? class_member_node_get_member(wrapper)
                : wrapper;
        if (classflat_stmt(env, members, member) != 0) {
          return -1;
        }
      }
    }
    break; /* 声明本体/装饰器走统一扫描（EXPR_CLASS_DECL 于 expr 层
              default 不下降，body 已显式展开不重复） */
  }
  case CLUX_NODE_STMT_STRUCT: {
    node_t *decl = stmt_struct_node_get_struct_decl(stmt);
    node_t *body = decl ? struct_decl_node_get_body(decl) : NULL;
    vec_t *kids = body ? node_get_children(body) : NULL;
    for (size_t idx = 0; kids && idx < vec_get_size(kids); idx++) {
      if (classflat_stmt(env, members, (node_t *)vec_get(kids, idx)) != 0) {
        return -1;
      }
    }
    break;
  }
  case CLUX_NODE_STMT_UNION: {
    node_t *decl = stmt_union_node_get_union_decl(stmt);
    node_t *body = decl ? union_node_get_body(decl) : NULL;
    vec_t *kids = body ? node_get_children(body) : NULL;
    for (size_t idx = 0; kids && idx < vec_get_size(kids); idx++) {
      if (classflat_stmt(env, members, (node_t *)vec_get(kids, idx)) != 0) {
        return -1;
      }
    }
    break;
  }
  case CLUX_NODE_STMT_BLOCK:
    effective = classflat_block_mask(env, members, stmt);
    break;
  default:
    break;
  }
  vec_t *children = node_get_children(stmt);
  for (size_t idx = 0; children && idx < vec_get_size(children); idx++) {
    node_t *child = (node_t *)vec_get(children, idx);
    if (!child) {
      continue;
    }
    if (classflat_is_stmt_child(node_get_kind(child))) {
      if (classflat_stmt(env, effective, child) != 0) {
        return -1;
      }
    } else {
      node_t *rep = classflat_expr(env, effective, child);
      if (rep) {
        classflat_swap_child(stmt, idx, rep);
      }
    }
  }
  if (effective != members) {
    delete_vec(&effective);
  }
  return env->failed ? -1 : 0;
}

/* ②e 驱动：① 模块名冲突域基线（raw 文本，含 $ 物化实例名）→ ② 类表
   构建（非泛型带体顶层 class 的 STMT_TYPE/STMT_VAR 成员：base=C$origin，
   撞名走 pass_synth_name mangling 后拷回 channel）→ ③ 名字叶换合成名
   （sema_ident_leaf 协议投 mount_arena；pub 随壳转 EXPORT 保公开性）→
   ④ 引用改写遍历（类体携成员表，模块级 NULL 表仅限定形态）→ ⑤ 物理
   平铺（类表倒 top_idx 序：成员倒 idx 摘壳不 delete（arena 通道同
   method 协议），正序前插宿主 class 语句位之前——typecheck 模块级 declare-
   before-use 要求产品在类字段引用前就位）。 */
int classflat_lift_members(pipe_ctx_t *ctx,
                           allocator_t *channel,
                           node_t *tree_in) {
  classflat_env_t env;
  env.ctx = ctx;
  env.channel = channel;
  env.failed = 0;
  env.classes = create_vec(channel);
  env.used = create_vec(channel);
  if (!env.classes || !env.used) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    if (env.classes) {
      delete_vec(&env.classes);
    }
    if (env.used) {
      delete_vec(&env.used);
    }
    return -1;
  }
  int result = 0;
  vec_t *top = node_get_children(tree_in);
  /* ① 模块名冲突域基线。 */
  for (size_t idx = 0; idx < vec_get_size(top); idx++) {
    node_t *stmt = (node_t *)vec_get(top, idx);
    if (!stmt) {
      continue;
    }
    node_kind_t kind = node_get_kind(stmt);
    node_t *name_node = NULL;
    if (kind == CLUX_NODE_STMT_CLASS) {
      node_t *decl = stmt_class_node_get_class_decl(stmt);
      name_node = decl ? class_decl_node_get_name(decl) : NULL;
    } else if (kind == CLUX_NODE_STMT_VAR) {
      name_node = stmt_var_node_get_name(stmt);
    } else {
      name_node = sema_stmt_name_node(stmt);
    }
    char *name = classext_name_text(channel, name_node);
    if (!name) {
      continue;
    }
    if (!vec_push(env.used, name)) {
      allocator_free(channel, (void **)&name);
      clux_context_diag(
          ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
      result = -1;
      goto cleanup;
    }
  }
  /* ② 类表构建。 */
  for (size_t idx = 0; idx < vec_get_size(top); idx++) {
    node_t *stmt = (node_t *)vec_get(top, idx);
    if (!stmt || node_get_kind(stmt) != CLUX_NODE_STMT_CLASS) {
      continue;
    }
    node_t *decl = stmt_class_node_get_class_decl(stmt);
    if (!decl || class_decl_node_get_generics(decl)) {
      continue; /* 泛型类留后续批次（对齐 ②d）；物化实例 GENERICS 已清 */
    }
    node_t *body = class_decl_node_get_body(decl);
    vec_t *kids = body ? node_get_children(body) : NULL;
    int has_member = 0;
    for (size_t midx = 0; kids && midx < vec_get_size(kids) && !has_member;
         midx++) {
      node_t *wrapper = (node_t *)vec_get(kids, midx);
      node_t *member =
          (wrapper && node_get_kind(wrapper) == CLUX_NODE_CLASS_MEMBER)
              ? class_member_node_get_member(wrapper)
              : NULL;
      if (member && (node_get_kind(member) == CLUX_NODE_STMT_TYPE ||
                     node_get_kind(member) == CLUX_NODE_STMT_VAR)) {
        has_member = 1;
      }
    }
    if (!has_member) {
      continue;
    }
    char *class_name =
        classext_name_text(channel, class_decl_node_get_name(decl));
    classflat_class_t *entry =
        class_name ? allocator_alloc(channel, sizeof *entry) : NULL;
    if (entry) {
      entry->members = create_vec(channel);
    }
    if (!class_name || !entry || !entry->members) {
      if (class_name) {
        allocator_free(channel, (void **)&class_name);
      }
      if (entry && entry->members) {
        delete_vec(&entry->members);
      }
      if (entry) {
        allocator_free(channel, (void **)&entry);
      }
      clux_context_diag(
          ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
      result = -1;
      goto cleanup;
    }
    entry->name = class_name;
    entry->stmt = stmt;
    entry->top_idx = idx;
    for (size_t midx = 0; kids && midx < vec_get_size(kids); midx++) {
      node_t *wrapper = (node_t *)vec_get(kids, midx);
      if (!wrapper || node_get_kind(wrapper) != CLUX_NODE_CLASS_MEMBER) {
        continue;
      }
      node_t *member = class_member_node_get_member(wrapper);
      if (!member) {
        continue;
      }
      node_kind_t mkind = node_get_kind(member);
      if (mkind != CLUX_NODE_STMT_TYPE && mkind != CLUX_NODE_STMT_VAR) {
        continue;
      }
      char *origin = classext_name_text(channel, classext_member_name(member));
      if (!origin) {
        continue;
      }
      size_t base_len = strlen(class_name) + 1 + strlen(origin);
      char *base = allocator_alloc(channel, base_len + 1);
      classflat_member_t *slot =
          base ? allocator_alloc(channel, sizeof *slot) : NULL;
      if (!base || !slot) {
        allocator_free(channel, (void **)&origin);
        allocator_free(channel, (void **)&base);
        if (slot) {
          allocator_free(channel, (void **)&slot);
        }
        clux_context_diag(
            ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
        result = -1;
        goto cleanup;
      }
      snprintf(base, base_len + 1, "%s$%s", class_name, origin);
      if (classflat_name_used(&env, base)) {
        char *mangled = pass_synth_name(ctx, base);
        char *copy = mangled ? dup_text(channel, mangled) : NULL;
        allocator_free(channel, (void **)&base);
        if (!copy) {
          allocator_free(channel, (void **)&origin);
          allocator_free(channel, (void **)&slot);
          clux_context_diag(
              ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
          result = -1;
          goto cleanup;
        }
        base = copy;
      }
      /* used 表只登记 base 的拷贝（冲突域判定用）；base 本体由
         slot->synth 独占持有，cleanup 两表各释放各的，避免双重
         释放（used 中基线模块名仍为本表独占）。 */
      char *used_entry = dup_text(channel, base);
      if (!used_entry) {
        allocator_free(channel, (void **)&origin);
        allocator_free(channel, (void **)&base);
        allocator_free(channel, (void **)&slot);
        clux_context_diag(
            ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
        result = -1;
        goto cleanup;
      }
      if (!vec_push(env.used, used_entry)) {
        allocator_free(channel, (void **)&used_entry);
        allocator_free(channel, (void **)&origin);
        allocator_free(channel, (void **)&base);
        allocator_free(channel, (void **)&slot);
        clux_context_diag(
            ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
        result = -1;
        goto cleanup;
      }
      slot->origin = origin;
      slot->synth = base;
      slot->stmt = member;
      slot->wrapper = wrapper;
      slot->idx = midx;
      slot->is_var = (mkind == CLUX_NODE_STMT_VAR);
      if (!vec_push(entry->members, slot)) {
        clux_context_diag(
            ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
        result = -1;
        goto cleanup;
      }
    }
    if (!vec_push(env.classes, entry)) {
      clux_context_diag(
          ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
      result = -1;
      goto cleanup;
    }
  }
  /* ③ 名字叶换合成名 + pub 转 EXPORT。 */
  for (size_t cidx = 0; cidx < vec_get_size(env.classes); cidx++) {
    classflat_class_t *entry = (classflat_class_t *)vec_get(env.classes, cidx);
    for (size_t midx = 0; midx < vec_get_size(entry->members); midx++) {
      classflat_member_t *slot =
          (classflat_member_t *)vec_get(entry->members, midx);
      node_t *name_ref = classext_member_name(slot->stmt);
      location_t fallback_loc = {0};
      const location_t *ref = name_ref ? node_get_location(name_ref) : NULL;
      if (!ref) {
        ref = &fallback_loc;
      }
      node_t *leaf = sema_ident_leaf(ctx, channel, slot->synth, ref);
      if (!leaf) {
        clux_context_diag(
            ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
        result = -1;
        goto cleanup;
      }
      if (slot->is_var) {
        stmt_var_node_set_name(slot->stmt, leaf);
      } else {
        stmt_type_node_set_name(slot->stmt, leaf);
      }
      /* set_name 只覆盖槽位不释放旧叶，旧名字叶脱离树后须显式释放
         （arena 通道 free no-op，golden 普通分配器通道防泄漏）。 */
      if (name_ref) {
        node_t *old_name = name_ref;
        delete_node(&old_name);
      }
      node_t *pub = class_member_node_get_pub(slot->wrapper);
      if (pub) {
        if (slot->is_var) {
          stmt_var_node_set_export(slot->stmt, pub);
        } else {
          stmt_type_node_set_export(slot->stmt, pub);
        }
        /* pub 已转移到 stmt EXPORT 槽（归整树释放），从 wrapper 摘除
           引用，防止 ⑤ 步释放 wrapper 时递归 double-free。 */
        node_set_child(slot->wrapper, CLUX_CLASS_MEMBER_PUB, NULL);
      }
    }
  }
  /* ④ 引用改写遍历。 */
  for (size_t idx = 0; idx < vec_get_size(top); idx++) {
    node_t *stmt = (node_t *)vec_get(top, idx);
    if (!stmt) {
      continue;
    }
    vec_t *members = NULL;
    if (node_get_kind(stmt) == CLUX_NODE_STMT_CLASS) {
      node_t *decl = stmt_class_node_get_class_decl(stmt);
      char *cname = classext_name_text(
          channel, decl ? class_decl_node_get_name(decl) : NULL);
      if (cname) {
        classflat_class_t *entry = classflat_class_lookup(&env, cname);
        if (entry) {
          members = entry->members;
        }
        allocator_free(channel, (void **)&cname);
      }
    }
    if (classflat_stmt(&env, members, stmt) != 0) {
      clux_context_diag(
          ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
      result = -1;
      goto cleanup;
    }
  }
  /* ⑤ 物理平铺：倒 top_idx 序（后位插入不扰前位下标），成员正序前插
     宿主 class 语句位。 */
  for (size_t cidx = vec_get_size(env.classes); cidx-- > 0;) {
    classflat_class_t *entry = (classflat_class_t *)vec_get(env.classes, cidx);
    node_t *decl = stmt_class_node_get_class_decl(entry->stmt);
    vec_t *owner = node_get_children(class_decl_node_get_body(decl));
    for (size_t midx = vec_get_size(entry->members); midx-- > 0;) {
      classflat_member_t *slot =
          (classflat_member_t *)vec_get(entry->members, midx);
      vec_erase(owner, slot->idx);
      /* 摘壳后 wrapper 已脱离树：member stmt 归 top 整树释放，先摘
         槽位引用再释放 wrapper 本体（arena 通道 free no-op，golden
         普通 分配器通道须显式释放防泄漏）。 */
      node_set_child(slot->wrapper, CLUX_CLASS_MEMBER_MEMBER, NULL);
      node_t *wrapper = slot->wrapper;
      delete_node(&wrapper);
    }
    size_t insert_at = entry->top_idx;
    for (size_t midx = 0; midx < vec_get_size(entry->members); midx++) {
      classflat_member_t *slot =
          (classflat_member_t *)vec_get(entry->members, midx);
      vec_insert(top, insert_at++, slot->stmt);
      node_set_parent(slot->stmt, tree_in);
    }
  }
cleanup:
  for (size_t cidx = 0; cidx < vec_get_size(env.classes); cidx++) {
    classflat_class_t *entry = (classflat_class_t *)vec_get(env.classes, cidx);
    for (size_t midx = 0; midx < vec_get_size(entry->members); midx++) {
      classflat_member_t *slot =
          (classflat_member_t *)vec_get(entry->members, midx);
      char *origin = slot->origin;
      allocator_free(channel, (void **)&origin);
      char *synth = slot->synth;
      allocator_free(channel, (void **)&synth);
      classflat_member_t *freed = slot;
      allocator_free(channel, (void **)&freed);
    }
    delete_vec(&entry->members);
    char *name = entry->name;
    allocator_free(channel, (void **)&name);
    classflat_class_t *freed = entry;
    allocator_free(channel, (void **)&freed);
  }
  delete_vec(&env.classes);
  for (size_t idx = 0; idx < vec_get_size(env.used); idx++) {
    char *name = (char *)vec_get(env.used, idx);
    allocator_free(channel, (void **)&name);
  }
  delete_vec(&env.used);
  return result;
}

/* ---- pass 入口（T2.1 拆层：fixpoint 段 install/instantiate 两层 + 残段） ----
   旧语义期残段轮内两段自 T2.1（US202612090001 §2.4/§2.7.1）起装入
   onion "generic" fixpoint 段（装配点在 pipeline.c，层表 id==1 特装）：
   install 层承载旧安装段（exec-1 安装 + comptime var 求值，首轮门控，
   游标 ctx->install_cursor 续跑，comptime if 拼接进 prog 的交织路径随
   层迁移）；instantiate 层承载旧收集段（泛型收集→物化→拼体，again 写
   ctx->fixpoint_pending——收敛谓词 pass_generic_converged 读，END 哨兵
   驱动回跳）。轮上限诊断点位保持在 install 层头部（与旧 while 循环顶部
   同点位同文案），装配点向引擎传 FIXPOINT_MAX_ROUNDS + 1 使末轮可达。
   残段承载收敛后三步与 ②b-门禁..⑥（T2.2 再拆六线性层），经段壳
   照常驱动（pass_id/synth_seq/arena 壳层赋值——安装段/物化轮不取号，
   pass_synth_name 消费点仅在残段 ②e）。 */

/* 段内持有包销毁：入段包为 {parser 外树, 承载 arena}（T2.2 起承载
   arena 块表恒空，树本体不归块表）——外树逐树销毁 + 承载 arena 批
   释放空块表，两者各销毁其一。T2.6 前按「arena 恒 NULL」旧前提二
   分：T2.2 起走 arena 分支吞掉外树即泄漏根源（段层失败通道）。 */
static pkg_t pkg_drop(pkg_t pkg) {
  if (pkg.ext_ast && pkg.ast) {
    delete_node(&pkg.ast);
  }
  if (pkg.arena) {
    pass_arena_t *arena = pkg.arena;
    pass_arena_destroy(&arena);
  }
  return PKG_NULL;
}

/* 段内层失败兜底（对齐旧 pass_shell 失败协议）：未自报错误时补管线级
   诊断（锚输入根 loc——面向用户源码）；已报（fail-fast 中止）不级联。 */
static pkg_t layer_fail(pipe_ctx_t *ctx, node_t *tree_in, pkg_t in) {
  if (!clux_context_diag_has_error(ctx->engine)) {
    location_t in_loc = *node_get_location(tree_in);
    clux_context_diag(ctx->engine,
                      CLUX_DIAG_ERROR,
                      &in_loc,
                      "pipeline semantic fixpoint failed");
  }
  return pkg_drop(in);
}

pkg_t pass_install_layer(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next) {
  node_t *tree_in = in.ast;
  if (!ctx || !tree_in) {
    return pkg_drop(in);
  }
  clux_context_t *engine = ctx->engine;
  allocator_t *channel = clux_context_get_allocator(engine);
  ctx->fixpoint_round++;
  ctx->pass_id = 1;
  if (ctx->fixpoint_round > (size_t)FIXPOINT_MAX_ROUNDS) {
    /* 轮上限检查点位 = 每轮首层头部（与旧 while 循环顶部同点位同
       文案）；引擎侧 FIXPOINT_MAX_ROUNDS + 1 上限使本诊断轮可达（引擎
       上限仅作不可达 backstop）。 */
    clux_context_diag(
        engine,
        CLUX_DIAG_ERROR,
        NULL,
        "generic materialization did not converge within %d rounds",
        (int)FIXPOINT_MAX_ROUNDS);
    return pkg_drop(in);
  }
  if (ctx->fixpoint_round != 1) {
    /* 安装段仅第一轮跑源前缀：物化实例体是编译器合成语句，不进安装
       段——exec-1 的实例求值走模板运行期通道（var n: Node[i32] 已在
       源前缀经 exec 实例化登记），再 exec 单态化体会撞自引用命名
       （struct 定义通道字段求值先于具名登记）；其内 comptime 构件/
       装饰器/引用折叠由收敛后的 ③④⑤ 全树处理覆盖。 */
    return onion_call_next(next, in);
  }
  ctx->synth_seq = 0;
  vec_t *names = create_vec(channel); /* comptime var 名表（借用顺序表） */
  if (!names) {
    clux_context_diag(engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return pkg_drop(in);
  }
  ctx->comptime_names = names;
  /* ① exec-1 独立环境：与语义 ctx 完全隔离的求值上下文。 */
  clux_context_t *exec1 = create_clux_context(channel);
  if (!exec1) {
    clux_context_diag(engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return pkg_drop(in);
  }
  ctx->exec1 = exec1;
  exec_call_install_executor(exec1);
  /* T2.1（US202612170001 §5.26 规则 1）：modules 表级共享——exec-1 借用
     会话拥有者（engine）的 modules 表，A::b 解析命中 engine 注册模块；
     exec-1 永不注册（owns_modules=false，create_module 被 T2.2 panic
     防护拦截），写入只来自 engine 填充。 */
  clux_context_share_modules(exec1, engine);
  /* ②b 泛型不动点外壳：物化环境堆迁移且随段轮存活（ctx->fixpoint，
     残段消费后销毁）；安装段游标 ctx->install_cursor 跨轮续跑（T2.0
     升 ctx 显式字段——持久游标，pkg 交接保留"游标即状态"语义）。 */
  generic_env_t *genv = allocator_alloc(channel, sizeof(generic_env_t));
  if (!genv || generic_env_init(genv, ctx, exec1, channel) != 0) {
    if (genv) {
      allocator_free(channel, (void **)&genv);
    }
    clux_context_diag(engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return pkg_drop(in);
  }
  ctx->fixpoint = genv;

  /* ② 源码序工作队列：声明安装 + comptime var 求值入常量表（后定义
     引用先定义，exec 侧作用域链天然承载顺序语义）。顶层 comptime if
     原位解析——选中臂语句拼接升模块级后按序接续处理（交织语义）；
     顶层 comptime foreach 校验+展开为单个 STMT_BLOCK 占位（沿旧
     generic-clone 顶层包块形态）。 */
  char *mirror_name = NULL; /* 引擎侧镜像名字（跨迭代续用，fail 统一释放；
                                allocator_free 置 NULL，重复释放安全） */
  {
    vec_t *prog = node_get_children(tree_in);
    while (ctx->install_cursor < vec_get_size(prog)) {
      node_t *stmt = (node_t *)vec_get(prog, ctx->install_cursor);
      if (!stmt) {
        ctx->install_cursor++;
        continue;
      }
      node_kind_t kind = node_get_kind(stmt);
      if (kind == CLUX_NODE_STMT_COMPTIME_IF) {
        node_t *arm = NULL;
        if (comptime_resolve_if(ctx, exec1, stmt, &arm) != 0) {
          goto fail;
        }
        vec_erase(prog, ctx->install_cursor); /* 先摘本节点再拼臂内容，
            游标不动接续处理 */
        if (arm) {
          vec_t *arm_children = node_get_children(arm);
          size_t arm_count = vec_get_size(arm_children);
          for (size_t a = 0; a < arm_count; a++) {
            vec_insert(prog, ctx->install_cursor + a, vec_get(arm_children, a));
          }
          node_resize_children(arm, 0); /* 借出后脱钩，壳槽位随壳释放 */
          delete_node(&arm);
        }
        delete_node(&stmt);
        continue;
      }
      if (kind == CLUX_NODE_STMT_COMPTIME_FOREACH) {
        node_t *block = create_stmt_block_node(channel);
        if (!block) {
          clux_context_diag(
              engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
          goto fail;
        }
        node_set_location(block, node_get_location(stmt));
        if (comptime_expand_foreach(
                ctx, channel, stmt, node_get_children(block), 0) != 0) {
          delete_node(&block);
          goto fail;
        }
        vec_erase(prog, ctx->install_cursor);
        vec_insert(prog, ctx->install_cursor, block);
        delete_node(&stmt);
        ctx->install_cursor++; /* 展开块为普通语句占位，队列不进入块
                                    内部 */
        continue;
      }
      int is_comptime = comptime_is_var(stmt);
      if (!is_comptime && !is_decl_stmt(kind)) {
        ctx->install_cursor++; /* 普通 var/import/extern：不安装（引用
                                    即报错语义保持） */
        continue;
      }
      if (is_decl_stmt(kind) && is_synthetic_decl_stmt(channel, stmt)) {
        ctx->install_cursor++; /* 编译器合成声明（物化体等）不进安装段
                                   （T2.2 跨 run 护栏，见 helper 注释） */
        continue;
      }
      /* 标记内建拦截（US202612180001 v2 D1，T1.2）：函数/类型级声明
         装饰器在下方 exec_node 安装通道内求值（exec_apply_decorator），
         keep/name 两标记不进 exec-1 求值——安装前先消费落 FUNC_DECL
         具名槽 / 报英文 error。非安装面（普通 var / 局部作用域）由
         decorate 层 decorate_sweep 顶部同一拦截接续覆盖。 */
      if (decorators_consume_markers(ctx, stmt) != 0) {
        goto fail;
      }
      /* US202612180001 v2 D4 表 #1/#2（T1.3）：export 函数与 main 入口
         协议函数自动打 keep（导出即公开可达 / 入口协议豁免）；pub class
         成员与 orig 名统一循环后 sweep 收尾。 */
      if (kind == CLUX_NODE_STMT_FUNC) {
        node_t *kdecl = stmt_func_node_get_func_decl(stmt);
        /* 泛型被饰函数前置拒绝（T1.2 D1 源码序首拦）：装饰器在下方
           exec_node 通道即被应用，泛型 func_template 值过不了 invoke
           交验——先于此处报语义化拒绝（decorate 层 decorate_func 顶部
           同款拦截，覆盖局部面与非安装面）。 */
        if (kdecl && stmt_func_node_get_decorator_count(stmt) > 0 &&
            func_decl_node_get_generics(kdecl)) {
          node_t *kname = func_decl_node_get_name(kdecl);
          clux_context_diag(
              engine,
              CLUX_DIAG_ERROR,
              node_get_location(kname ? kname : stmt),
              "decorators on generic functions are not supported");
          goto fail;
        }
        if (kdecl &&
            (stmt_func_node_get_export(stmt) || is_main_entry_func(kdecl)) &&
            sema_marker_mark_keep(channel, kdecl) != 0) {
          clux_context_diag(
              engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
          goto fail;
        }
      }
      /* comptime var 声明形态（comptime var a: T;，5.14 规则 5）：放行
         经 exec_node 走 exec 声明通道（TDZ 注册进 exec-1），不报错；
         编译期 TDZ 检查由 exec 求值通道的消费检查报错后经下方转发。
         ---- 跨 run 缓存短路（US202612170001 T3.1）：编排器阶段 3 全量
         跑复扫同一棵树，生产方模块的 solidify 已毁原树——重评跨模块
         函数调用会读已释放的函数体 AST。命中 engine 侧模块 scope 镜像
         缓存即跳过重评，向本轮 exec-1 补绑定镜像值（declare_value 的
         BORROWED 路径按类型尺寸 memcpy，数据自包含；FUNC 值内嵌
         engine 拥有的 clux_function_t 指针，会话级存活），供 comptime
         按名折叠通道消费。真重复名首轮已在 exec-1 隔离 scope 撞
         duplicate 报错（镜像点位于 exec-1 求值之后），此处命中只会是
         跨 run 幂等复扫，直接复用；exec-1 已绑定（前向声明+定义同轮
         双 stmt 边界）时原绑定优先。 */
      allocator_free(channel, (void **)&mirror_name);
      mirror_name = install_mirror_name(channel, stmt);
      clux_scope_t *module_scope =
          (mirror_name && ctx->sema->module_preset &&
           clux_context_get_current_module(engine) == ctx->sema->module)
              ? clux_module_get_scope(ctx->sema->module)
              : NULL;
      clux_value_t *cached =
          module_scope ? clux_scope_get(module_scope, mirror_name) : NULL;
      clux_value_t *value = NULL;
      if (cached) {
        clux_value_t *bound =
            clux_scope_get(clux_context_get_scope(exec1), mirror_name);
        value = bound
                    ? bound
                    : clux_context_declare_value(
                          exec1, cached, mirror_name, node_get_location(stmt));
      } else {
        value = exec_node(exec1, stmt);
      }
      if (fwd_exec1_diag(ctx, exec1, stmt)) {
        goto fail;
      }
      if (is_real_error(value)) {
        value_diag(ctx, stmt, value);
        goto fail;
      }
      /* names 表只收定义形态（有初值）：声明（TDZ）不折叠——引用在
         定义前经消费检查报编译期 TDZ，定义后正常折叠。 */
      if (is_comptime && stmt_var_node_get_value(stmt)) {
        node_t *name_node = stmt_var_node_get_name(stmt);
        char *name = location_get(node_get_location(name_node), channel);
        if (!name || !value) {
          if (name) {
            allocator_free(channel, (void **)&name);
          }
          clux_context_diag(engine,
                            CLUX_DIAG_ERROR,
                            node_get_location(stmt),
                            "comptime variable declaration failed");
          goto fail;
        }
        vec_push(names, name);
        /* const_defs 登记（T12 修③）：comptime var 摘除后 typecheck /
             flowcheck 需要名字+类型承载可解析性（初值合法性判别 / 影子
             安装 / 模块帧补收）；值真值走 exec-1 折叠通道，表不存数值。
             name / type_name 均 independent 拷贝持有（names 表条目在
             pass 收尾另有释放；exec-1 类型对象随 pass 销毁不可借用），
             归 sema_destroy 逐条释放。
             T2.2 按名幂等：comptime var 摘除在 comptime 层，截断跑（编
             排器路由）不达该层而树跨 run 保留——同 sema 复跑时本轮会
             重复扫到，先查后插防 const_defs 重复登记。 */
        int registered = 0;
        for (size_t c = 0; c < vec_get_size(ctx->sema->const_defs); c++) {
          sema_const_def_t *prev =
              (sema_const_def_t *)vec_get(ctx->sema->const_defs, c);
          if (strcmp(prev->name, name) == 0) {
            registered = 1;
            break;
          }
        }
        if (!registered) {
          sema_const_def_t *def =
              allocator_alloc(channel, sizeof(sema_const_def_t));
          char *def_name = NULL;
          char *type_copy = NULL;
          if (def) {
            size_t nlen = strlen(name) + 1;
            def_name = allocator_alloc(channel, nlen);
          }
          clux_type_t *vtype = value ? clux_value_get_type(value) : NULL;
          const char *type_name = vtype ? clux_type_get_name(vtype) : NULL;
          if (def && def_name && type_name && type_name[0]) {
            size_t tlen = strlen(type_name) + 1;
            type_copy = allocator_alloc(channel, tlen);
          }
          if (!def || !def_name || (type_name && type_name[0] && !type_copy)) {
            if (def_name) {
              allocator_free(channel, (void **)&def_name);
            }
            if (type_copy) {
              allocator_free(channel, (void **)&type_copy);
            }
            if (def) {
              allocator_free(channel, (void **)&def);
            }
            clux_context_diag(
                engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
            goto fail;
          }
          memcpy(def_name, name, strlen(name) + 1);
          if (type_copy) {
            memcpy(type_copy, type_name, strlen(type_name) + 1);
          }
          memset(def, 0, sizeof(*def));
          def->name = def_name;
          def->value.type_name = type_copy;
          switch (vtype ? clux_type_get_kind(vtype) : CLUX_TYPE_ERROR) {
          case CLUX_TYPE_BOOL:
            def->value.kind = SEMA_CONST_BOOL;
            break;
          case CLUX_TYPE_F32:
          case CLUX_TYPE_F64:
            def->value.kind = SEMA_CONST_FLOAT;
            break;
          default:
            def->value.kind = SEMA_CONST_INT;
            break;
          }
          vec_push(ctx->sema->const_defs, def);
        }
      }
      allocator_free(channel, (void **)&mirror_name);
      ctx->install_cursor++;
    }
    /* ---- engine 侧模块值镜像（US202612170001 T3.1，delta-design §5.1
       时序）：install 层运行的 engine 侧（pipeline 入口已置 current
       module），把模块面值本体登记进模块 scope——orchestrate 阶段 1 只
       登记名字/exports 门禁（orch_declare_symbols），值本体缺席会让消费
       方 A::b 经共享 modules 表命中后按未定义符号路径报错。镜像统一
       收尾落（循环体内不镜像）：POD 变量取 exec-1 终值（TDZ 声明+定义
       对终值一次定格，逐语句镜像会让定义语句被自己的 TDZ 占位短路），
       FUNC 按名取最后一条 stmt（5.14 前向声明+定义形态取定义体）。收尾
       落保证同 run 内上方 cached 查询永不命中——短路命中面收敛为跨 run
       幂等复扫（阶段 3 全量跑复扫同树）。镜像为机会性会话级缓存：FUNC
       签名引用 engine scope 未落的用户类型、终值非 builtin POD 时跳过
       （error 值只入 errors 向量不污染 diag 表），跨 run 缓存 miss 走
       exec-1 重评回退，不失败管线。comptime var 镜像走 declare_value
       的 BORROWED 路径（按类型尺寸 memcpy 得 engine 持有的数据副本），
       随即 retype 到 engine 侧同 kind 不朽类型——exec-1 类型对象随
       pass 销毁不可借用（const_defs 登记 invariant 同款）。 */
    /* module_preset 门卫（T3.1）：pipeline 惰性兜底（T1.4 先查后建）下
       current_module == sema->module 同样成立，不能单独作门——单模块直走
       测试（golden_env/sema_walk）不经编排器，镜像/短路必须整体关闭。 */
    if (ctx->sema->module_preset &&
        clux_context_get_current_module(engine) == ctx->sema->module) {
      clux_scope_t *mod_scope = clux_module_get_scope(ctx->sema->module);
      clux_scope_t *exec1_scope = clux_context_get_scope(exec1);
      for (size_t m = vec_get_size(prog); m > 0;
           m--) { /* 逆序：同名取最后一条 */
        node_t *stmt = (node_t *)vec_get(prog, m - 1);
        if (!stmt) {
          continue;
        }
        node_kind_t mkind = node_get_kind(stmt);
        int m_comptime = comptime_is_var(stmt);
        if (mkind != CLUX_NODE_STMT_FUNC && !m_comptime) {
          continue;
        }
        char *mname = install_mirror_name(channel, stmt);
        if (!mname) {
          continue;
        }
        if (mod_scope && clux_scope_get(mod_scope, mname)) {
          allocator_free(channel, (void **)&mname);
          continue; /* 跨 run 幂等：已镜像即终值定格 */
        }
        clux_value_t *mirror = NULL;
        clux_type_t *retype_to = NULL;
        if (mkind == CLUX_NODE_STMT_FUNC) {
          node_t *decl = stmt_func_node_get_func_decl(stmt);
          clux_value_t *fv = decl ? exec_func_decl_value(engine, decl) : NULL;
          if (fv && !clux_value_is_error(fv)) {
            mirror = fv;
          }
        } else if (exec1_scope && stmt_var_node_get_value(stmt)) {
          clux_value_t *final = clux_scope_get(exec1_scope, mname);
          if (final && !clux_value_is_error(final)) {
            clux_type_kind_t fkind =
                clux_type_get_kind(clux_value_get_type(final));
            clux_type_t *eng_type = clux_context_builtin_type(engine, fkind);
            if (eng_type && mirror_scalar_pod_kind(fkind)) {
              mirror = final;
              retype_to = eng_type;
            }
          }
        }
        if (mirror && mod_scope) {
          clux_value_t *named = clux_context_declare_value(
              engine, mirror, mname, node_get_location(stmt));
          if (clux_value_is_error(named)) {
            value_diag(ctx, stmt, named);
            allocator_free(channel, (void **)&mname);
            goto fail;
          }
          if (retype_to) {
            clux_value_retype(named, retype_to);
          }
        }
        allocator_free(channel, (void **)&mname);
      }
    }
    /* US202612180001 v2 D3（T1.3）：全树标记 sweep 收尾——install 时机
       名叶仍是源码名（lift mangle 前），每个 FUNC_DECL 一趟附源码名
       orig；pub class 成员函数补 keep。合成点产物产生于后续层，归
       T1.4。两槽 presence 短路保证幂等。 */
    if (install_marker_sweep(ctx, tree_in) != 0) {
      clux_context_diag(
          engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
      goto fail;
    }
  }
  allocator_free(channel, (void **)&mirror_name);
  return onion_call_next(next, in);
fail:
  allocator_free(channel, (void **)&mirror_name);
  return layer_fail(ctx, tree_in, in);
}

pkg_t pass_instantiate_layer(pipe_ctx_t *ctx, pkg_t in, layer_next_t *next) {
  node_t *tree_in = in.ast;
  if (!ctx || !tree_in) {
    return pkg_drop(in);
  }
  clux_context_t *engine = ctx->engine;
  generic_env_t *genv = (generic_env_t *)ctx->fixpoint;
  ctx->pass_id = 1;
  ctx->fixpoint_pending = 0;
  /* ②b 收集段：定义收集（幂等）→ 使用点收集（跳过泛型定义——体内
     自引用由物化克隆器消费，对齐旧管线规则）→ 物化（拼了体则置
     again 写 ctx->fixpoint_pending——收敛信号唯一写者，END 哨兵经
     收敛谓词读取驱动回跳/出段；嵌套泛型靠下一轮登记驱动收敛）。 */
  vec_t *prog = node_get_children(tree_in);
  size_t total = vec_get_size(prog);
  for (size_t d = 0; d < total; d++) {
    if (generic_def_collect(genv, (node_t *)vec_get(prog, d)) != 0) {
      clux_context_diag(
          engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
      return pkg_drop(in);
    }
  }
  /* T2.2 编排器种子优先消费（定义方管线）：跨模块实例化请求（编排器
     路由轮 push 进 seed_instances）在本地使用点收集前物化为 owned 实
     例——本地同实名使用点随后经 generic_instance_find 共享同一条目；
     物化体由 inst_materialize 如常尾插（归属定义方）。 */
  if (consume_seed_instances(genv) != 0) {
    return layer_fail(ctx, tree_in, in);
  }
  for (size_t d = 0; d < total; d++) {
    node_t *stmt = (node_t *)vec_get(prog, d);
    if (!stmt || generic_stmt_is_def(stmt)) {
      continue;
    }
    if (collect_subscript(genv, stmt) != 0) {
      return layer_fail(ctx, tree_in, in);
    }
    if (collect_call(genv, stmt) != 0) {
      return layer_fail(ctx, tree_in, in);
    }
  }
  int again = 0;
  if (inst_materialize(genv, tree_in, &again) != 0) {
    return layer_fail(ctx, tree_in, in);
  }
  /* T2.2 尾插补偿（US202612160001）：收集先于物化，本趟物化的新体要
     下一轮才被收集——编排器截断跑（onion_run_upto 止于本层）无 END
     哨兵轮驱动，跨模块路由会漏掉物化体内的新请求（box 物化体内
     mod::Inst 字段）。对新增顶层语句区间补收集+物化直至稳定，保证
     层返回时树上全部使用点已登记。全量跑同效：等效提前一轮收敛，
     终态与轮驱动收敛一致（收集/登记均按名查重幂等）。 */
  size_t scanned = total; /* 源前缀区间已由上方收集环覆盖 */
  for (;;) {
    vec_t *prog_now = node_get_children(tree_in);
    size_t now = vec_get_size(prog_now);
    if (now <= scanned) {
      break;
    }
    for (size_t d = scanned; d < now; d++) {
      node_t *stmt = (node_t *)vec_get(prog_now, d);
      if (!stmt || generic_stmt_is_def(stmt)) {
        continue;
      }
      if (collect_subscript(genv, stmt) != 0 || collect_call(genv, stmt) != 0) {
        return layer_fail(ctx, tree_in, in);
      }
    }
    scanned = now;
    int appended = 0;
    if (inst_materialize(genv, tree_in, &appended) != 0) {
      return layer_fail(ctx, tree_in, in);
    }
    if (!appended) {
      break;
    }
  }
  if (vec_get_size(genv->instances) > (size_t)GENERIC_MAX_INSTANCES) {
    clux_context_diag(engine,
                      CLUX_DIAG_ERROR,
                      NULL,
                      "generic materialization exceeded %d instances",
                      (int)GENERIC_MAX_INSTANCES);
    return pkg_drop(in);
  }
  ctx->fixpoint_pending = again;
  return onion_call_next(next, in);
}

/* 收敛谓词（END 哨兵回调，§2.4）：pending=0 即收敛出段。 */
bool pass_generic_converged(pipe_ctx_t *ctx) {
  return ctx->fixpoint_pending == 0;
}

/* 段跨轮状态统一回收（pipeline_onion_run 失败分支调用）：install/
   instantiate 层失败时残段未及消费，genv/names/exec1 由本单点回收；
   残段路径已自行清空并置 NULL（防双重释放）。 */
void pass_semantic_abort(pipe_ctx_t *ctx) {
  if (!ctx) {
    return;
  }
  allocator_t *channel = clux_context_get_allocator(ctx->engine);
  if (ctx->fixpoint) {
    generic_env_destroy((generic_env_t *)ctx->fixpoint);
    allocator_free(channel, (void **)&ctx->fixpoint);
  }
  if (ctx->comptime_names) {
    for (size_t idx = 0; idx < vec_get_size(ctx->comptime_names); idx++) {
      char *name = (char *)vec_get(ctx->comptime_names, idx);
      allocator_free(channel, (void **)&name);
    }
    delete_vec(&ctx->comptime_names);
  }
  if (ctx->exec1) {
    delete_clux_context(&ctx->exec1);
  }
}

/* 残段 语义期残段 已按 T2.2 拆为六个线性层文件（comptime/decorate/
   classext/classhook/classflat/solidify.c），本文件降格为语义期共享
   助手宿主：上述各层引用的变换函数实现留此，段层（install/
   instantiate）与跨轮状态回收（pass_semantic_abort）同驻。旧单趟
   sweep 已拆为 comptime/decorate 两通道 walk（comptime_sweep/
   decorate_sweep，声明见 sema_internal.h）。 */
