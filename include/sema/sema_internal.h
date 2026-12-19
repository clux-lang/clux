/* sema 内部共享声明：门面（sema.c 生命周期 + walk/emit 接线）与管线
   pass 文件（语义期/typecheck/mount/desugar..hoist/flowcheck/output）之间的契约，
   不对外安装。T12 切换批后旧 walk/emit 收集表通道全部删除，仅保留
   pass 文件真实消费的字段/类型/声明。 */
#ifndef _H_SEMA_INTERNAL_
#define _H_SEMA_INTERNAL_

#include "core/location.h"
#include "engine/context.h"
#include "engine/module.h"
#include "parser/node.h"
#include <stddef.h>
#include <stdint.h>

#include "sema/fixpoint.h"
#include "sema/pass_ctx.h"
#include "sema/sema.h"

/* sema 本体定义（sema.c 生命周期 + 各 pass 共享）。字段语义见
   sema_create / delta-design §2。 */
struct _clux_sema_t {
  clux_context_t *ctx;        /* 借用：engine 侧全部状态（scope/module/diag） */
  allocator_t *out_allocator; /* 借用：输出产物（program_t）的唯一分配来源 */
  clux_module_t *module; /* 借用：ctx 的 modules 注册表持有（runner
                                 入口创建/复用 "main" 模块时写入） */
  int module_preset; /* 1 = 编排器预绑模块（orchestrate 置位，US202612170001
                         T3.1）：engine 侧模块值镜像/跨 run 缓存短路只在
                         编排器多模块会话有意义；单模块直走（pipeline 惰性
                         兜底 "main"，T1.4 先查后建）保持 0，不启用镜像——
                         module 与 current_module 的相等性在兜底路径同样
                         成立，不能作为镜像门卫。 */
  int walked;        /* 0 未走 / 1 已走（walk 只允许一次） */
  vec_t *type_results; /* sema_type_result_t*，类型结果表（§8.5）：
                          typecheck 记固化树节点指针，closure..hoist/输出期直接命中 */
  node_t *final_tree; /* 管线固化树（borrow via final_arena）：walk 成功后
                          挂载，emit 纯克隆源；归 final_arena 批量释放，
                          不单独 free */
  clux_type_t *return_type; /* 借用：当前函数签名返回类型上下文（§8.8 P9
                               return 匹配；NULL=不在函数体/void/未定局），
                               check_func_decl 进出体保存恢复配对 */
  vec_t *dfa_entries; /* sema_dfa_entry_t*，局部 var 赋值状态栈（§8.6）；
                          函数体帧内活动（dfa_frames>0），帧进出整体换栈 */
  size_t dfa_frames; /* 函数体帧嵌套层数：>0 时 DFA 消费点生效（模块级
                          语句与预扫描不启用，§8.6 只管函数体局部 var） */
  vec_t *dfa_marks; /* size_t 水位标记栈：scope 进出配对截断 entries */
  int addr_of_exempt; /* M1-4 取址豁免标志（US202612150001 规则 5 覆盖②）：
                          `.&` 操作数是名字根成员链时置 1，链根名字的
                          check_dfa_consume 跳过报错（地址转交非值读取）；
                          check_expr(left) 前后保存恢复，嵌套不泄漏。 */
  int construct_in_var_value; /* var VALUE 槽构造上下文（批F-2 字段槽放行）：
                                 STMT_VAR 检查初值前置 1、检查完清 0；
                                 CONSTRUCT 分支持第一层捕获后即清——放行面
                                 精确对齐 raii fields plan（只退 var VALUE 槽
                                 一层构造的直接字段，嵌套/其余位置不退）。 */
  clux_type_t *construct_slot_target; /* 槽位目标类型（批F-3 到位判定）：
                                         STMT_VAR 检查初值前置=标注类型、
                                         检查完清 NULL；EXPR_CONSTRUCT 捕获
                                         即清——位置构造只有第一层可判位。 */
  clux_type_t *addr_of_out_slot; /* M2-1 隐式 TDZ 改写门槽（US202612150001
                                     规则 9）：调用点实参位 *out 形参且实参
                                     是隐式 TDZ 名字根成员链取址时前置借
                                     用，`.&` 检查点据此把 plain *T 产物
                                     升级 *out T（ptr base 判等才放行）；
                                     实参演算完即清，逐实参独立判位。 */
  clux_type_t *current_class_type; /* 类内上下文（#412 可见性判定）：检查
                                      中的 class 方法体所属类型（借用）。
                                      typecheck 现行不 walk class 方法体，
                                      恒 NULL=类外判定；方法体检查通道
                                      接入后在此设置/清除。 */
  sema_fixpoint_t fixpoint; /* 不动点表（2.11）：语义期 id/展示名分离的
                               元数据侧，typecheck 收尾挂载器写入，closure/lift/method
                               消费（display 改写），输出期消解。 */
  pass_arena_t *final_arena; /* 管线最终 arena（delta-design 2.5）：链上
                                最后一个 pass arena 持最终固化树，生命
                                周期延至 sema_destroy。重复 run 先释放
                                旧槽。 */
  pass_arena_t *mount_arena; /* 挂载文本 arena（2.11 实况修订）：树上
                                id 叶/数值后缀等 loc 文本指针的分配通道。
                                pass arena 在链交替中被销毁，而挂载文本
                                随固化树存活至输出期，故投本 arena
                                （sema 生命周期，覆盖归一期全程）。 */
  /* 兼容表：generic_defs/instance_bodies 恒空（新链路由 语义期 物化
     拼树处理，表不写入、循环零迭代）；const_defs 由 语义期 求值
     comptime var 后写入（T12 修③）——条目 {name, kind, type_name}
     独立拷贝持有（sema_destroy 释放），值真值走 exec-1 折叠通道；
     typecheck 影子安装 / 初值合法性判别 / flowcheck 模块帧补收三处消费。 */
  vec_t *generic_defs;    /* sema_generic_def_t*（§2.3 副本路径） */
  vec_t *const_defs;      /* sema_const_def_t*（§2.1 副本路径） */
  vec_t *instance_bodies; /* sema_instance_body_t*（§2.3 副本路径） */
  vec_t *out_gate_nodes; /* node_t*，out 位置门禁已报节点（M1-5 幂等去重）：
                             闭包捕获/返回类型被 帧 内检查与签名重建两条
                             通道求值，同一节点只报一次。 */
  vec_t *dead_disposes; /* node_t*，M3-1 死析构 CALL 表（US202612150001
                           规则 13）：flowcheck 判别 hoist 块尾析构调用
                           目标全路径从未初始化（!assigned && !ever）时
                           记入；紧跟其后的 erase_out 层在 STMT_BLOCK 克隆
                           时剪除对应 STMT_EXPR（undefined 变量不析构）。
                           节点指针键控的轮内状态，pipeline 每轮入口与
                           type_results/out_gate_nodes 同步清空；条目纯
                           借用（node 归固化树/arena），destroy 只销壳。 */
  vec_t *unused_funcs;  /* node_t*，reach 层产出的不可达报根 FUNC_DECL
                          （US202612180001 v2 D5）：源码序、仅报根（非根
                          死函数被产物内死函数引用，cbe attribute 无需
                          覆盖）；终态树节点借用（final_tree 有效期内
                          消费，cbe join 归 T3.1）；reach 入口重建 +
                          sema_clear_type_results 管线入口清空双保险；
                          destroy 只销壳。 */
  /* T2.2（US202612160001）跨模块泛型实例化路由三表（编排器中转协议）：
     cross_requests 由 instantiate 层收集使用方请求（module/instance 名
     与定位均 independent 持有，sema_destroy 释放）；seed_instances 由
     编排器 push 种子实例合成名（char*，instantiate 层消费即释放）；
     materialized_names 是已物化实例名持久登记（char*，independent 持
     有）——多轮截断跑复用同一 sema 时 genv 按轮重建，本表防物化体
     重复尾插；同 sema 单次全量 run 下行为与旧链路恒等。 */
  vec_t *cross_requests;     /* sema_cross_request_t* */
  vec_t *seed_instances;     /* char*（种子实例合成名） */
  vec_t *materialized_names; /* char*（已物化实例名） */
};

/* T2.2 跨模块实例化请求（instantiate 层登记 → 编排器聚合路由）。
   三字符串均 independent 持有（sema_destroy 释放）；loc 为使用点定位
   快照（location_t 值拷贝，filename 归 location 表稳定）。 */
typedef struct {
  char *module_name; /* 目标模块名（`shapes::Box[...]` 的 shapes） */
  char *inst_name;   /* 实例合成名（Box$i32） */
  location_t loc;    /* 使用点定位（编排器诊断用） */
} sema_cross_request_t;

/* §8.6 DFA 条目：局部 var 的赋值状态。name 归 ctx allocator（条目
   死亡即释放）；assigned=1 已赋 / 0 未赋（含 var x: T; 与 = undefined，
   两者运行期同为 TDZ 起点）。查找自栈顶向下取首个同名条目（内层
   遮蔽外层，与 scope 语义对齐；截断保证同级/臂内条目随块死亡）。 */
typedef struct {
  char *name;
  int assigned;
  int out_root; /* M1-4 out 绑定根（US202612150001 规则 5 覆盖①）：值位
                   `out T` 形态 var 声明置 1——out 契约编码在 DFA 绑定
                   （非类型对象，M1-1 值位 out 类型层零职责裁决），
                   `t.a.&` 检查点按链根查此字段升级 *out 产物。 */
} sema_dfa_entry_t;

/* 类型结果表条目（§8.5 第一版）：节点 → 类型（借用，类型归 context 的
   具名类型表/children 表托管）。typecheck 记录三类锚点：STMT_VAR 语句
   节点（标注优先、推断兜底）、EXPR_CONSTRUCT_FIELD 节点（字段值演算类
   型）、foreach 迭代变量 name 节点（标注优先、iterable 元素类型兜底）。
   同节点后写覆盖先写（NULL 不覆盖——首次成功的推断不被降级清掉）。 */
typedef struct {
  node_t *node;      /* 借用：固化树锚点节点 */
  clux_type_t *type; /* 借用：typecheck 演算结果 */
} sema_type_result_t;

/* typecheck 记录通道（§8.5）：NULL type 不覆盖既有条目。 */
void sema_record_node_type(clux_sema_t *sema, node_t *node, clux_type_t *type);

/* 管线轮入口清表（§8.5 单轮生命周期）：表键是节点指针，跨轮残留
   条目遇输入树地址复用会假命中——pipeline_onion_run 每轮入口调用。 */
void sema_clear_type_results(clux_sema_t *sema);

/* 泛型定义条目（§2.3）：模块级泛型声明名 → 定义语句（借用原树）。
   恒空兼容表元素类型（typecheck 循环代码零改写保留）。 */
typedef struct {
  char *name;   /* 泛型名（ctx allocator），如 List */
  node_t *stmt; /* 借用：泛型定义语句 */
} sema_generic_def_t;

/* 常量值：comptime var 的 CTFE 求值结果。整数按 magnitude+negative
   存（与 exec 字面量解码同构），type_name/suffix 均为静态串
   （suffix NULL 表示无后缀整数，类型默认 i32）。 */
typedef enum {
  SEMA_CONST_INT,
  SEMA_CONST_FLOAT,
  SEMA_CONST_BOOL,
} sema_const_kind_t;

typedef struct {
  sema_const_kind_t kind;
  int negative;          /* INT 符号（magnitude 恒非负存储） */
  uint64_t magnitude;    /* INT 幅值 */
  double float_value;    /* FLOAT */
  int bool_value;        /* BOOL */
  const char *type_name; /* "i32"/"f64"/"bool" 等静态串 */
  const char *suffix;    /* 字面量后缀（静态串），BOOL 为 NULL */
} sema_const_t;

/* 常量定义条目（恒空兼容表元素类型，typecheck 循环代码零改写保留）。 */
typedef struct {
  node_t *stmt;       /* 借用：comptime var 语句 */
  char *name;         /* 常量名（ctx allocator），引用点匹配键 */
  sema_const_t value; /* CTFE 求值结果 */
} sema_const_def_t;

/* 实例体条目（§2.3 完整版 + T12 修④）：一个实参组合 → 约束检查元数据
   （语义期 物化收敛后登记，typecheck §8.9 P12 消费）。stmt/args 为
   channel 深克隆独立持有（原树与借用实参随 fold/摘除即亡）；
   inst_stmt 借用固化树节点——final arena 批量释放，sema_destroy
   绝不 delete。 */
typedef struct {
  node_t *stmt;       /* 拥有：泛型定义语句深克隆（含约束槽） */
  char *base;         /* 泛型名（ctx allocator），rename 匹配键 */
  char *name;         /* 实例名（ctx allocator），如 List$i32 */
  vec_t *param_names; /* char* 按序形参名（无名参数记 NULL） */
  vec_t *args;        /* 拥有：实参深克隆，与形参同序（包槽=聚合 TUPLE 克隆） */
  node_t *pack_arg;   /* 防御保留（恒 NULL）：包槽克隆已入 args */
  node_t *inst_stmt; /* 借用：固化树中的物化体指针（T12 修④ 按名回填），
                         NULL=回填未命中（防御态，跳过） */
} sema_instance_body_t;

/* typecheck.c（T5）：typecheck 值/表达式检查——原 check.c 值/表达式半部的
   管线内副本（算法零改写，编排差异见 typecheck.c 头注释）。语义期 ⑥ 深克隆
   之后对固化树全树演算（type_results 记固化树节点指针，closure/lift
   sema_get_node_type 直接命中）；演算环境为主 engine（名字登记进
   module scope，diag 直达）。返回 0 = 演算完成（诊断经 diag 表另行
   查询），非 0 = 输入坏。 */
int typecheck_run(clux_sema_t *sema, node_t *tree);

/* ---- 语义期共享（semantic.c 宿主，T2.2 拆层升格）：泛型物化环境
   类型（install/instantiate 段层与 comptime 层 prologue 交叉消费）
   与六线性层编排引用的变换函数。符号按层职责语义命名（T3.1 迁移定稿）。 ---- */

#define GENERIC_MAX_INSTANCES 1024  /* 实例总数上限（防发散） */
#define GENERIC_INFER_MAX_PARAMS 16 /* CALL 推导类型参数上限（静态数组定长） */

/* 顶层泛型定义条目：name = 声明名（比较用文本，channel 分配）。 */
typedef struct generic_def_s {
  char *name;
  node_t *stmt; /* 工作树借用（物化源，不持有） */
  int consumed; /* 有实例消费（收敛后摘除）；无实例模板保留 */
} generic_def_t;

/* 实例条目：name = 合成实例名（进树文本，pass arena——fold 出口借它
   建 identifier，永不单独释放）。args 元素混合借用（树上实参 / DEFAULT
   借用）与 owned（包 TUPLE、推导绑定叶）——owned_args 置位区分，
   destroy 时逐个 delete。去重键 = 合成名字符串（替代旧
   module_declare 通道）。 */
typedef struct generic_instance_s {
  char *name;
  generic_def_t *def;
  vec_t *param_names; /* char*：泛型形参名（channel，无名条目 NULL） */
  vec_t *args;        /* node_t*：对位实参（借用/owned 混合） */
  int owned_args;     /* args 全 owned（推导首登形态），destroy 递删 */
  node_t *owned_pack; /* 下标形态包段 TUPLE（复制新叶，destroy 时单独删） */
  int materialized;   /* 物化体已拼接 prog 尾 */
  int cross; /* T2.2 跨模块命中实例：fold 换 BINARY(::) 形态而
                         非裸名叶（物化体归定义方，引用改写为
                         `mod::InstName`）；def/args 恒空，destroy 零碰 */
} generic_instance_t;

/* 使用点条目（fold 按节点指针匹配）：SUBSCRIPT=整棵折叠；CALL=只换
   callee 叶。base loc fold 时从树上现取（指针即真相）。 */
typedef struct generic_site_s {
  node_t *node;
  generic_instance_t *inst;
  int is_call;
} generic_site_t;

typedef struct generic_env_s {
  pipe_ctx_t *ctx;
  clux_context_t *exec1;
  allocator_t *channel; /* 比较文本/表容器通道（env 销毁统一释放） */
  vec_t *defs;
  vec_t *instances;
  vec_t *sites;
} generic_env_t;

/* 旧语义期残段：id/合成名字叶（进树终态）——文本 pass_arena_alloc、节点
   经 channel、loc 借 ref 的 line/col/filename + offset 指向 arena 文本
   + synthetic 标记（unparse 按区间原文输出，check '$' 豁免）。 */
node_t *sema_ident_leaf(pipe_ctx_t *ctx,
                        allocator_t *channel,
                        const char *text,
                        const location_t *ref);

/* mount.c（T7a，2.11 收尾挂载器）：typecheck 成功后对固化树先序遍历——
   STMT_VAR TYPE 槽缺失回填（§2.8 分层 + typecheck 类型结果表兜底）、
   函数定义名挂 $f$N（结构化路径键）、CALL callee 裸名按作用域栈解析
   命中函数绑定换 id 叶。0 = 完成，非 0 = 失败（diag 已报）。 */
int mount_ids(pipe_ctx_t *ctx, node_t *tree);

/* sema.c：按 node kind 分派取声明的泛型参数表（GENERIC_PARAMS），非泛型
   声明返回 NULL。typecheck 的 §8.9 约束检查按它对齐形参与实例实参。 */
node_t *sema_stmt_generics_node(node_t *stmt);

/* mount.c（T12 切换批自 render.c 迁入）：尾部剥类型后缀（与
   parser/literal.c 同一白名单）。返回后缀静态串或 NULL，*num_len 写
   数字部分长度。typecheck/raii 字面量类型判别与 mount 回填共用。 */
const char *
sema_render_strip_suffix(const char *text, size_t len, size_t *num_len);

/* ---- semantic.c 内六线性层（T2.2 拆自残段 语义期残段）引用的
   变换函数（实现留 semantic.c，层文件仅编排调用；符号按所属层
   前缀命名——comptime_/decorate_/classext_/classhook_/classflat_/
   solidify_/generic_，T3.1 迁移定稿）。返回 0 成功 / -1 失败
   （diag 已报）或产物指针。 ---- */

/* comptime 判据与求值 */
int comptime_is_var(node_t *stmt);
int comptime_resolve_if(pipe_ctx_t *ctx,
                        clux_context_t *exec1,
                        node_t *stmt,
                        node_t **selected);
int comptime_expand_foreach(pipe_ctx_t *ctx,
                            allocator_t *channel,
                            node_t *stmt,
                            vec_t *siblings,
                            size_t at);

/* 旧单趟 sweep 拆二（T2.2：comptime/decorate 分层编排，walk 算法
   零改写）：comptime 通道管嵌套位 if 剪枝/foreach 展开（idx 不动
   复扫语义保留）；decorate 通道管普通 var 装饰器材质化（comptime
   var 跳过）。返回 0 成功 / -1 失败（diag 已报）。 */
int comptime_sweep(pipe_ctx_t *ctx,
                   clux_context_t *exec1,
                   allocator_t *channel,
                   node_t *node);
int decorate_sweep(pipe_ctx_t *ctx,
                   clux_context_t *exec1,
                   allocator_t *channel,
                   node_t *node,
                   bool in_func);

/* decorate 通道 */
int decorate_var(pipe_ctx_t *ctx,
                 clux_context_t *exec1,
                 allocator_t *channel,
                 node_t *var,
                 bool module_level);
int decorate_func(pipe_ctx_t *ctx,
                  clux_context_t *exec1,
                  allocator_t *channel,
                  node_t *stmt,
                  bool in_func);

/* 标记打标服务（US202612180001 v2 D3/D4，实现宿主 semantic.c，T1.4 起
   classhook/desugar/lifecycle/closure 合成点共享）：合成点产物 FUNC_DECL
   附语义名 orig + 打 keep；幂等（槽 presence 短路）。返回 0 成功 /
   -1 OOM。 */
int sema_marker_attach_orig_name(allocator_t *channel, node_t *decl);
int sema_marker_mark_keep(allocator_t *channel, node_t *decl);
/* reach 层报根打 unused 标注（US202612180001 v2 D5 第 5 步，T3.1 cbe
   消费）：UNUSED 槽 presence 即位，合成 EXPR_BUILTIN 叶（不带实参），
   location 借 decl 首址标 synthetic。幂等（槽 presence 短路）。
   返回 0 成功 / -1 OOM。 */
int sema_marker_mark_unused(allocator_t *channel, node_t *decl);

/* classext 通道（②c extends 成员迁移展开） */
int classext_expand(pipe_ctx_t *ctx, allocator_t *channel, node_t *tree_in);

/* classhook 通道（②b 门禁 + ②d 四钩子合成） */
int classhook_gate_ctors(pipe_ctx_t *ctx,
                         allocator_t *channel,
                         node_t *tree_in);
int classhook_synth(pipe_ctx_t *ctx, allocator_t *channel, node_t *tree_in);

/* classflat 通道（②e 成员平铺） */
int classflat_lift_members(pipe_ctx_t *ctx,
                           allocator_t *channel,
                           node_t *tree_in);

/* solidify 通道（⑤ 折叠 + ⑥ 固化克隆） */
int solidify_fold_children(pipe_ctx_t *ctx,
                           clux_context_t *exec1,
                           allocator_t *facade,
                           vec_t *names,
                           node_t *node);
node_t *solidify_clone_tree(allocator_t *facade, node_t *src);

/* 段收敛三步（comptime 层 prologue：fixpoint 段收敛后、⑥ 克隆前） */
int generic_instance_bodies_register(pipe_ctx_t *ctx, generic_env_t *env);
int generic_fold_sites(generic_env_t *env, node_t *node);
void generic_remove_consumed_defs(generic_env_t *env, node_t *tree_in);
void generic_env_destroy(generic_env_t *env);
node_t *sema_stmt_name_node(node_t *stmt);

/* ---- raii 组共享（T2.3-b 拆自 raii 组旧单趟 单趟驱动器，实现落
   src/sema/raii_service.c）：数据结构与跨文件服务函数原型。T2.3-c 拆层
   后由 raii_anon/raii_lifecycle/raii_hoist 三层共用；共享服务符号 raii_ 前缀
   （T3.1 命名迁移定稿）。 ---- */
/* ---- 数据结构 ---- */

/* 生命周期钩子（模块级方法，method 全局化产物）：struct 名 + 方法名
   （__dispose__/__init__/__init_copy__）+ 方法 id 叶文本（$f$N，
   合成体钩子调用的 callee）+ self/第二形参形态。 */
typedef struct {
  char *struct_name; /* channel：fixpoint key 头段 */
  char *method;      /* channel：fixpoint key 尾段 */
  char *id_name;     /* channel：方法名叶 $f$N 文本 */
  int self_ptr;      /* self 形参类型为指针形态 → self 直传 */
  int src_ptr;       /* __init_copy__ 第二形参指针形态 → 源取 .& */
  int init_single; /* __init__ 有非 self 形参（param1 TYPE 槽已记录，
                        批F-3 裁决三：有钩子必须用钩子，形参个数与匹配
                        由退化产物的调用交验报错） */
  node_t *init_param_type; /* __init__ 首个非 self 形参 TYPE 槽（输入树借用，
                              plan 时惰性求值——scan 期类型面未定型，任意
                              形参个数都记录，$tmp:U 中转标注用） */
} raii_hook_t;

/* 匿名构造条目（预扫描收集，输入树借用）。 */
typedef struct {
  node_t *node; /* 输入树 TYPE 槽 NULL 的 EXPR_CONSTRUCT */
  char *name;   /* channel：nonamed$N */
  int consumed; /* #444 批次2：整槽逐字段退化消费（收尾合成跳过空壳） */
} anon_entry_t;

/* 块级名字绑定（#dispose 裸名字实参 / disposable 判定的查名面）。 */
typedef struct {
  char *name;        /* channel */
  clux_type_t *type; /* 引擎类型（借用，可 NULL=未解析） */
} raii_bind_t;

/* unwind 统一栈条目：defer（重发 $defer$N.$callee 调用）或
   dispose（$dispose$T(varname.&) 调用），登记序即执行逆序。 */
typedef struct {
  int is_defer;
  const location_t *loc; /* 借用输入树（var 语句位） */
  char *name;            /* channel：defer=$defer$N；dispose=目标变量名 */
  const char *callee;    /* dispose：$dispose$T（mount_arena 借用） */
  clux_type_t *type;     /* dispose：条目类型（$ret 物化 unwind 反查） */
} raii_ref_t;

/* 顶级函数表条目（树上类型重放器）：id 叶文本 → RETURN 槽类型表达式
   借用。closure/lift/method 后全树函数均在顶级；闭包实例 var 名与函数 id 同名
   （$callee 协议），id 直调与闭包实例调用统一经本表重放返回类型。 */
typedef struct {
  char *id_text;    /* channel */
  node_t *ret_expr; /* 借用输入树（RETURN 槽），可 NULL=void/无 */
  node_t *params;   /* 借用输入树（PARAMS 槽），可 NULL=无（实参传递退化） */
} raii_func_t;

/* lift 临时条目（§4.17 P3 语句槽捕获，flush 在槽边界）。 */
typedef struct {
  char *name;            /* channel：$tmp$N */
  node_t *type_node;     /* 预渲染类型表达式（emit 时移入提升 var） */
  const char *callee;    /* mount_arena 借用：$dispose$T */
  const location_t *loc; /* 借用输入树 */
  node_t *value;         /* 临时根克隆体（emit 时移入提升 var） */
  clux_type_t *type;     /* 引擎类型（借用；#444 批次2提升 var 到位构造用） */
} hoist_temp_t;

/* $dispose$T 合成登记（类型指针去重 + 成分递归登记）。copy/assign 表
   复用同构（callee 前缀分 $copy$/$assign$）。assign 款跨型（鸭子互赋）
   条目 src_type != NULL：callee 为 $assign$<dst>$<src>，合成体参数
   self: *dst / o: *src、跳过宿主 __assign__ 钩子纯按字段转交。 */
typedef struct {
  clux_type_t *type;     /* 引擎类型（借用）= 目标侧 dst */
  clux_type_t *src_type; /* ASSIGN 跨型：源侧 src（借用，NULL=同型） */
  location_t loc;        /* 首登记使用点（拷贝，offset 借输入树文本） */
  const char *callee;    /* mount_arena：$dispose$<mangled> */
} raii_dispose_entry_t;

/* 生命周期合成函数族模式：dispose（析构）/copy（拷贝构造）/
   assign（赋值）。mangle/register/谓词按 mode 参数化，容器款
   copy/assign 延后（.#take 破坏性取载荷无借用读取面）。 */
typedef enum raii_life_mode {
  RAII_LIFE_DISPOSE,
  RAII_LIFE_COPY,
  RAII_LIFE_ASSIGN,
} raii_life_mode_t;

typedef struct {
  pipe_ctx_t *ctx;
  allocator_t *facade;  /* pass arena 门面：产物树分配通道 */
  allocator_t *channel; /* engine 主 allocator：瞬态 scratch */
  clux_sema_t *sema;
  sema_fixpoint_t *fp;
  vec_t *hooks;        /* raii_hook_t*（驱动器收尾释放） */
  vec_t *anons;        /* anon_entry_t*（收集序） */
  vec_t *stack;        /* raii_ref_t*（unwind 统一栈） */
  vec_t *binds;        /* raii_bind_t*（块级名字栈） */
  vec_t *disposes;     /* raii_dispose_entry_t*（登记序） */
  vec_t *copies;       /* raii_dispose_entry_t*：$copy$T 合成登记 */
  vec_t *assigns;      /* raii_dispose_entry_t*：$assign$T 合成登记 */
  vec_t *known;        /* char*：既有 $dispose$ 顶级函数名（幂等去重） */
  vec_t *funcs;        /* raii_func_t*（重放器顶级函数表） */
  vec_t *lift_temps;   /* hoist_temp_t*（语句槽捕获 pending） */
  size_t lift_counter; /* $tmp$N/$ret$N 取号（同空间） */
  size_t init_counter; /* $tmp$init$N 取号（实参传递物化，独立空间） */
  int lift_active;     /* 语句槽武装标志（guard 捕获门） */
  int lift_skip_top;   /* var/return VALUE 槽顶层直通 */
  size_t func_mark;    /* 函数边界水位（return unwind 底） */
  size_t loop_mark;    /* 循环边界水位（break/continue unwind 底） */
  node_t *cur_ret_expr; /* 当前函数体 RETURN 槽类型表达式（借用输入树，
                           块通道 return 退化判定；函数边界进出配对） */
  int phase; /* 三趟切面（T2.3-c）：LIFECYCLE 裸克隆 / HOIST 武装提
                升——共享骨架 raii_clone/块通道按此分流 */
  vec_t *ret_exempt; /* char*：本函数 return 值槽引用的 $ 合成名 var
                        （lifecycle 趟发射 $ret 物化豁免面，借用 funcs
                        扫描；R2：hoist 趟 unwind 登记跳过） */
} raii_env_t;

/* 三趟切面（T2.3-c，§2.7.4）：anon（原名回填+合成，IN_PLACE）→
   lifecycle（lc 退化/实参物化/#dispose 脱糖/鸭子 assign 改写，裸克隆）
   → hoist（lift 提升/unwind/循环降维/三表收尾，武装克隆）。lifecycle
   趟与 hoist 趟共享克隆骨架（raii_hoist.c），phase 字段单点分流。 */
typedef enum raii_phase {
  RAII_PHASE_LIFECYCLE,
  RAII_PHASE_HOIST,
} raii_phase_t;

/* ---- lifecycle 构造规划家族数据结构（T2.3-c 自 raii 组旧单趟
   上移，三文件共用；符号 lifecycle_ 前缀，T3.1 迁移定稿） ---- */

#define LIFECYCLE_NEST_MAX 8 /* 嵌套调用递归深度上限（#403 防御） */

typedef enum {
  LIFECYCLE_NONE = 0,
  LIFECYCLE_INIT,        /* 同型构造 + __init__ → 到位构造 */
  LIFECYCLE_COPY,        /* 同型已有值 + __init_copy__ → 复制构造 */
  LIFECYCLE_INIT_SINGLE, /* 异型已有值 + __init__ → 隐式构造 */
  LIFECYCLE_ANON_COPY,   /* 匿名构造源（TYPE 槽 NULL）+ 指针 self
                        __init_copy__ → 三连（#413 §5.16.5-6：临时
                        物化 → 复制到目标位 → 临时析构——匿名对象
                        的代价，删批F-3 铺平路径） */
  LIFECYCLE_SYNTH_COPY, /* 同型已有值 + 无 __init_copy__ 钩子 + 非平凡
                        struct（含 class 字段等）→ 合成 $copy$T 调用
                        （#438 裁决①：与 $dispose$T 同构的模块级合成
                        体，class 字段经其全局化钩子） */
  LIFECYCLE_ANON_FIELDS, /* #444 批次2：匿名位置构造源 + struct 宿主 →
                        逐字段构造退化（用户裁决：非平凡只在具体字段
                        上——平凡字段直赋、class 字段经 __init_copy__
                        转交、非平凡 struct 字段经 $copy$F 合成体），
                        VALUE → undefined */
} lifecycle_kind_t;

typedef struct {
  lifecycle_kind_t kind;
  raii_hook_t *hook;       /* __init__ / __init_copy__（指针 self）；
                              SYNTH_COPY 未用（合成体无钩子） */
  clux_type_t *param_type; /* ANON_COPY：三连目标类型（var 声明类型，
                              引擎类型借用）；SYNTH_COPY：同型源类型
                              （$copy$ 登记用）；ANON_FIELDS：逐字段
                              目标类型（同 var 声明类型） */
  anon_entry_t *anon;      /* ANON_FIELDS：整槽消费的匿名条目（收尾
                              synth 跳过空壳 nonamed$N）；NULL = 反查
                              未命中（防御，仍退化不跳合成） */
} lifecycle_plan_t;

/* 实参命中条目（§3.15.5 实参传递物化，#403 嵌套铺平）：CALL 实参为
   用户名字叶/构造表达式 + 形参类型 struct T 时物化 $tmp$init$N。 */
typedef struct {
  size_t arg_idx;                  /* CALL 实参下标（含闭包 env 偏移） */
  size_t path[LIFECYCLE_NEST_MAX]; /* 嵌套路径（#403 外部铺平）：外→内逐层
                                 实参下标；depth = 0 时未用 */
  size_t depth;                    /* 嵌套深度（0 = 直接实参） */
  clux_type_t *type;               /* 形参类型（引擎类型借用） */
  raii_hook_t *hook; /* 命中钩子：__init_copy__（form 1）/ __init__
                        （form 2/3/4，hooks 表借用，指针 self） */
  int form;          /* 0 占位不用；1/2 = 名字源；3/4 = 构造源
                        （#402，lifecycle_construct_form） */
  int emitted;       /* 前段完整发射标记（Case I / 嵌套经提升，
                              post 跳过；#403） */
  clux_type_t *param_type;  /* form 4：三连目标类型（hit->type 同源） */
  hoist_temp_t *lift_entry; /* Case II 消费标记（NULL = 未消费）：
                                 构造被提升为 $tmpM 叶时指向提升条目 */
  node_t *lift_src; /* Case II：提升条目消费前的构造克隆体（init 实参） */
} lifecycle_arg_hit_t;

typedef struct {
  lifecycle_arg_hit_t *hits; /* channel（可 NULL=count 0） */
  size_t count;
} lifecycle_args_plan_t;

/* return 值槽退化命中（$ret 物化）。 */
typedef struct {
  clux_type_t *type; /* 返回类型（引擎类型借用） */
  raii_hook_t *hook; /* 命中钩子：__init_copy__（同型）/ __init__（隐式/
                        构造源） */
  int form;          /* 0 = 名字源（COPY/INIT_SINGLE）；3/4 = 构造源
                        （#402，lifecycle_construct_form） */
  clux_type_t *param_type; /* form 4：三连目标类型（plan->type 同源） */
} lifecycle_ret_plan_t;

/* 匿名构造字段命中（#444 批次2 逐字段退化）。 */
typedef struct {
  size_t elem_idx;         /* CONSTRUCT 构造元素下标 */
  clux_type_t *type;       /* 字段类型（引擎类型借用） */
  raii_hook_t *hook;       /* 命中钩子：__init_copy__（form 1/4，匿名
                        构造源三连 #413）/ __init__（form 2/3） */
  int form;                /* 0 占位不用；1/2 = 名字源；3/4 = 构造源
                        （#402，lifecycle_construct_form） */
  clux_type_t *param_type; /* form 4：三连目标类型（hit->type 同源） */
  hoist_temp_t *lift_entry; /* Case II 消费标记（NULL = 未消费）：
                                 字段值构造被提升为 $tmpM 叶时指向条目 */
  node_t *lift_src; /* Case II：提升条目消费前的构造克隆体（init 实参） */
} lifecycle_field_hit_t;

typedef struct {
  lifecycle_field_hit_t *hits; /* channel（可 NULL=count 0） */
  size_t count;
} lifecycle_fields_plan_t;

/* raii_service.c：文本/节点合成基础、类型求值（raii_type_eval/
   raii_expr_type）、hook/known/funcs 预扫描、life（dispose|copy|assign）
   登记与 mangle、binds 名字栈、$dispose$/$copy$/$assign$ 合成器与
   raii_render_type/raii_set_text_loc 渲染。实现原样自单趟平移。 */
node_t *raii_text_node(raii_env_t *env,
                       node_kind_t kind,
                       const char *text,
                       const location_t *ref);
node_t *raii_ident(raii_env_t *env, const char *name, const location_t *ref);
node_t *raii_symbol(raii_env_t *env, const char *text, const location_t *ref);
void raii_synth_loc(node_t *node, const location_t *ref);
int raii_is_name_form(node_t *node);
char *raii_leaf_text(raii_env_t *env, node_t *leaf);
int raii_leaf_prefix(node_t *leaf, const char *prefix);
int raii_leaf_u64(raii_env_t *env, node_t *node, uint64_t *out);
node_t *raii_numeric(raii_env_t *env, size_t value, const location_t *ref);
node_t *raii_binary(raii_env_t *env,
                    const char *op,
                    node_t *left,
                    node_t *right,
                    const location_t *ref);
node_t *raii_prefix_expr(raii_env_t *env,
                         const char *op,
                         node_t *operand,
                         const location_t *ref);
node_t *raii_wrap_postfix(raii_env_t *env, node_t *operand, const char *op);
node_t *raii_member_access(raii_env_t *env,
                           const char *base,
                           const char *name,
                           const location_t *ref);
node_t *raii_builtin_node(raii_env_t *env,
                          const char *name,
                          node_t *arg,
                          const location_t *ref);
node_t *raii_call_stmt_of(raii_env_t *env,
                          node_t *callee,
                          node_t *target,
                          int take_addr,
                          const location_t *ref);
node_t *raii_wrap_if(raii_env_t *env,
                     node_t *cond,
                     node_t *stmt,
                     const location_t *ref);
clux_type_t *raii_type_find(raii_env_t *env, const char *name);
clux_type_t *raii_type_eval(raii_env_t *env, node_t *node);
raii_hook_t *
raii_find_hook(raii_env_t *env, const char *struct_name, const char *method);
raii_hook_t *raii_implicit_init_hook(raii_env_t *env,
                                     const char *struct_name,
                                     clux_type_t *src);
const char *raii_life_prefix(raii_life_mode_t mode);
const char *raii_life_hook_method(raii_life_mode_t mode);
vec_t **raii_life_table(raii_env_t *env, raii_life_mode_t mode);
int raii_type_needs_life(raii_env_t *env,
                         clux_type_t *type,
                         raii_life_mode_t mode);
int raii_type_needs_dispose(raii_env_t *env, clux_type_t *type);
const char *raii_mangle_type_name(raii_env_t *env, clux_type_t *type);
const char *
raii_text_join(raii_env_t *env, const char *a, const char *sep, const char *b);
const char *
raii_life_mangle(raii_env_t *env, clux_type_t *type, raii_life_mode_t mode);
const char *raii_life_mangle2(raii_env_t *env,
                              clux_type_t *dst,
                              clux_type_t *src,
                              raii_life_mode_t mode);
int raii_life_known(raii_env_t *env, const char *callee, raii_life_mode_t mode);
const char *
raii_life_callee_of(raii_env_t *env, clux_type_t *type, raii_life_mode_t mode);
const char *raii_callee_of(raii_env_t *env, clux_type_t *type);
const char *raii_life_register_impl(raii_env_t *env,
                                    clux_type_t *dst,
                                    clux_type_t *src,
                                    const location_t *loc,
                                    raii_life_mode_t mode);
const char *raii_life_register(raii_env_t *env,
                               clux_type_t *type,
                               const location_t *loc,
                               raii_life_mode_t mode);
const char *raii_dispose_register(raii_env_t *env,
                                  clux_type_t *type,
                                  const location_t *loc);
const char *raii_life_register2(raii_env_t *env,
                                clux_type_t *dst,
                                clux_type_t *src,
                                const location_t *loc,
                                raii_life_mode_t mode);
int raii_bind_push(raii_env_t *env, const char *name, clux_type_t *type);
clux_type_t *raii_bind_find(raii_env_t *env, const char *name);
void raii_binds_truncate(raii_env_t *env, size_t base);
int raii_scan_funcs(raii_env_t *env, node_t *program);
raii_func_t *raii_func_find(raii_env_t *env, const char *text);
clux_type_t *raii_expr_type(raii_env_t *env, node_t *node);
int raii_param_is_ptr(raii_env_t *env, node_t *decl, size_t param_idx);
int raii_is_lifecycle_method(const char *tail);
int raii_scan_hooks(raii_env_t *env, node_t *program);
int raii_scan_known(raii_env_t *env, node_t *program);
int raii_set_text_loc(raii_env_t *env,
                      node_t *node,
                      const char *text,
                      const location_t *ref);
node_t *
raii_render_type(raii_env_t *env, clux_type_t *type, const location_t *loc);
node_t *raii_dispose_call_of(raii_env_t *env,
                             clux_type_t *target_type,
                             node_t *target,
                             const location_t *loc);
node_t *raii_synth_dispose(raii_env_t *env, const raii_dispose_entry_t *entry);
node_t *raii_synth_copy_assign(raii_env_t *env,
                               const raii_dispose_entry_t *entry,
                               raii_life_mode_t mode);

/* raii_anon.c（T2.3-c，表位 12）：匿名构造具名化——scan 判 TYPE 槽
   NULL → nonamed$N 原位回填 + 尾部全量合成（PASS_IN_PLACE）。 */
int anon_scan(raii_env_t *env, node_t *node);
anon_entry_t *anon_find(raii_env_t *env, node_t *src);
node_t *anon_synth(raii_env_t *env, const anon_entry_t *anon);

/* raii_lifecycle.c（T2.3-c，表位 13）：lc 退化（var/args/ret/fields 四
   槽）+ #dispose 脱糖 + 鸭子 assign 改写——LIFECYCLE 裸克隆单趟；由
   raii_hoist.c 共享骨架经 phase 门调用。 */
int raii_is_dispose_builtin(node_t *node);
node_t *lifecycle_desugar_dispose(raii_env_t *env, node_t *src);
void lifecycle_args_plan_call(raii_env_t *env,
                              node_t *call,
                              lifecycle_args_plan_t *plan);
void lifecycle_plan(raii_env_t *env, node_t *stmt, lifecycle_plan_t *plan);
int hoist_emit_vars_lc(raii_env_t *env, node_t *block, size_t base);
int lifecycle_emit(raii_env_t *env,
                   node_t *out,
                   node_t *clone,
                   const lifecycle_plan_t *plan,
                   vec_t *posts);
void lifecycle_args_plan(raii_env_t *env,
                         node_t *stmt,
                         lifecycle_args_plan_t *plan);
void lifecycle_args_plan_free(raii_env_t *env, lifecycle_args_plan_t *plan);
node_t *lifecycle_args_locate_stmt_expr(raii_env_t *env,
                                        node_t *clone,
                                        size_t lift_base,
                                        int *lifted_call);
int lifecycle_args_emit_pre(raii_env_t *env,
                            node_t *out,
                            node_t *stmt_clone,
                            node_t *call,
                            int root_lifted,
                            lifecycle_args_plan_t *plan,
                            size_t lift_base);
int lifecycle_args_emit_post(raii_env_t *env,
                             node_t *out,
                             lifecycle_args_plan_t *plan,
                             node_t *call,
                             size_t lift_base);
void lifecycle_ret_plan(raii_env_t *env,
                        node_t *stmt,
                        lifecycle_ret_plan_t *plan);
int lifecycle_ret_emit(raii_env_t *env,
                       node_t *out,
                       node_t *ret_clone,
                       const lifecycle_ret_plan_t *plan);
void lifecycle_fields_plan(raii_env_t *env,
                           node_t *stmt,
                           lifecycle_fields_plan_t *plan);
void lifecycle_fields_plan_free(raii_env_t *env, lifecycle_fields_plan_t *plan);
int lifecycle_fields_consume(raii_env_t *env,
                             node_t *clone,
                             lifecycle_fields_plan_t *plan,
                             size_t lift_base);
int lifecycle_fields_emit(raii_env_t *env,
                          node_t *out,
                          node_t *clone,
                          lifecycle_fields_plan_t *plan);
int lifecycle_assign_rewrite(raii_env_t *env, node_t *out, node_t *stmt);

/* output.c（US202612160001 T3.4 从 static 升格）：模块 id 短 hash 锚定
   ——name + 固定盐过 FNV-1a 32 位，渲染八位小写十六进制；重跑幂等，
   仅 cbe 消费（模块前缀命名输入）。orchestrate 多模块编排覆写
   module_name（engine 模块名 stem → 项目根相对路径）后，须以同函数
   同步重锚 hash，保持 name/hash 同源。 */
void sema_anchor_module_hash(program_t *program, const char *name);

/* raii_hoist.c（T2.3-c，表位 14）：unwind 栈/lift 提升/exit 展开/loop
   降低——HOIST 武装单趟；raii_clone 是三趟共享的克隆骨架（按 phase 门
   分流），hoist_is_root 为 lifecycle 侧 field_src_ok 借用的根判定。 */
node_t *raii_clone(raii_env_t *env, node_t *src);
int hoist_is_root(raii_env_t *env, node_t *node);

/* pipeline.c（T3.2，US202612090001 delta-design §4.2/§7）：层名截断
   运行入口——golden seam 收编（onion 装配 + fixpoint 段 + 入口承载
   arena + final_arena 收尾是管线私有状态机，测试无法直调
   onion_run_upto，双份装配拒绝）。last_layer = 层名（§2.6 十九层表
   之一，含该层截断）；NULL = 全量（onion_run）。未知名：诊断
   "unknown pipeline layer %s" + 拒绝（不消耗输入树）。表位族
   pipeline_run_upto/pass_count/pass_name 已从产品头 pipeline.h 退役
   （delta-spec REMOVED #1 归档达成）。本头不对外安装且整体无
   extern "C" 包装——该声明是唯一被 C++ 测试直调的符号，按符号级
   条件 extern "C" 处理（产品头惯例是整头包装，此处收窄到单声明）。 */
#ifdef __cplusplus
extern "C" {
#endif
node_t *
pipeline_onion_run(clux_sema_t *sema, node_t *program, const char *last_layer);
#ifdef __cplusplus
}
#endif

#endif
