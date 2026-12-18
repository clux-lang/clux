/* typecheck 层——call/member/构造协议（T2.4 拆分）：
   名字查找与泛型使用判定、safe_cast 缝隙、构造到位协议（隐式
   __init__/槽位覆盖检查）、函数与成员调用检查、out 签名清除。 */
#include "sema/typecheck_internal.h"

/* ---- P9：语句级检查 ---- */

/* 兼容判定（§8.4）：值与目标类型恒等或经引擎 safe_cast 吸收即兼容
   （var 初始化/赋值/实参/return 与运行期走同一通道，失败消息天然与
   exec 逐字一致）。任一侧不可演算或类型族值降级放行（P9 不硬报
   未知形态）。不兼容返回真 error（调用侧转 diag），兼容返回 NULL。 */
clux_value_t *check_safe_cast_gap(clux_sema_t *sema,
                                  clux_value_t *value,
                                  clux_type_t *target) {
  if (!value || !target || check_is_opaque_value(value)) {
    return NULL;
  }
  clux_type_t *source = clux_value_get_type(value);
  if (clux_type_equal(source, target)) {
    return NULL;
  }
  clux_value_t *cast = clux_context_safe_cast(sema->ctx, value, target, NULL);
  return check_is_real_error(cast) ? cast : NULL;
}

/* 规则10 降级门（US202612150001 delta-spec §5.17）：*out T 实参传 *T
   形参放行（已履行/已消解 out 指针降级读）；base 严格判等——不泛化
   clux_type_extends（struct 向下兼容/const 协变、*void 吸收不连带放
   开，维持既有严格判等负例）；TDZ 拒绝由 flowcheck 逃逸门单独把关
   （flowcheck_out.c 分工注释锚定：降级门归 typecheck 层消费）。 */
static int check_out_downgrade_ok(clux_type_t *atype, clux_type_t *ptype) {
  return atype && ptype && clux_type_is_out_qualified(atype) &&
         !clux_type_is_out_qualified(ptype) &&
         clux_type_kind_unwrap(atype) == CLUX_TYPE_PTR &&
         clux_type_kind_unwrap(ptype) == CLUX_TYPE_PTR &&
         clux_type_equal(clux_type_get_ptr_base(atype),
                         clux_type_get_ptr_base(ptype));
}

/* 隐式构造资格（白皮书 §3.15 统一钩子协议，批F-3 裁决三：有钩子必须
   用钩子，与 raii raii_implicit_init_hook 同谓词）：目标为 class 且带
   指针 self 的 __init__ method 即命中退化（#420 三表删除后钩子宿主
   仅 class——struct 是纯数据记录，无钩子，走 memcpy/报错通道）。
   命中还须退化为 T::__init__(a.&, src) 调用后可交验通过：__init__
   恰一值形参且 source 判等（与调用交验同判据）——退化产物发生在
   typecheck 之后，flowcheck 无实参交验通道，此处的静态镜像校验就是
   唯一把关点（#420：class↔class / struct→class 异型赋值静默位拷贝
   缺口由此收口）。check 放行面严格 ⊆ raii 退化面（var 定义槽/直调
   实参/return/var VALUE 槽一层构造字段），命中即免 safe_cast 报错；
   不命中仍按通道报错（memcpy 直通只限无钩子类型，§3.15）。值 self
   钩子维持非合法形态（不命中）。 */
int check_implicit_init_hit(clux_type_t *target,
                            clux_type_t *source,
                            node_t *source_node) {
  /* raii 四槽退化均以名字形态源为前提（raii_is_name_form 门控），check
     放行面须 ⊆ 退化面：字面量/成员访问等非名字叶源 raii 不退化，
     放行会造成静默位拷贝初始化（缺口 3b）。 */
  if (!check_is_name_form(source_node) || !target || !source ||
      clux_type_get_kind(target) != CLUX_TYPE_CLASS ||
      !clux_class_is_method(target, "__init__")) {
    return 0;
  }
  const clux_class_attr_t *attr = clux_class_find_attr(target, "__init__");
  clux_value_t *fn = attr ? attr->value : NULL;
  clux_type_t *ftype = fn ? clux_value_get_type(fn) : NULL;
  if (!ftype || clux_type_get_kind(ftype) != CLUX_TYPE_FUNC ||
      clux_func_param_count(ftype) != 2) {
    return 0;
  }
  clux_type_t *self_param = clux_func_get_param(ftype, 0);
  if (!self_param || clux_type_get_kind(self_param) != CLUX_TYPE_PTR) {
    return 0;
  }
  return clux_type_equal(source, clux_func_get_param(ftype, 1));
}

/* 构造源隐式构造资格（批F-3 裁决一/二，与 raii lifecycle_plan INIT_ARG 分支
   同谓词）：初值是构造表达式（匿名 .{...} / 异型 .V{args}）且目标 T
   带指针 self + 至少一个非 self 形参的 __init__ → raii 退化为
   var $tmp:U = <构造>; T::__init__(a.&, $tmp)，V→U 兼容经 var 初始化
   safe_cast 通道兜底。命中即免 gap 报错；无 __init__ 或无值形参不命中
   （memcpy/报错通道不受影响）。 */
int check_construct_init_hit(clux_type_t *target) {
  if (!target || clux_type_get_kind(target) != CLUX_TYPE_CLASS ||
      !clux_class_is_method(target, "__init__")) {
    return 0;
  }
  const clux_class_attr_t *attr = clux_class_find_attr(target, "__init__");
  clux_value_t *fn = attr ? attr->value : NULL;
  clux_type_t *ftype = fn ? clux_value_get_type(fn) : NULL;
  if (!ftype || clux_type_get_kind(ftype) != CLUX_TYPE_FUNC ||
      clux_func_param_count(ftype) < 2) {
    return 0;
  }
  clux_type_t *self_param = clux_func_get_param(ftype, 0);
  clux_type_t *param = clux_func_get_param(ftype, 1);
  if (!self_param || !param ||
      clux_type_get_kind(self_param) != CLUX_TYPE_PTR) {
    return 0;
  }
  return 1;
}

/* 到位钩子存在性（批F-3 位置构造放行判定）：T 带指针 self 的 __init__
   即钩子存在，形参个数不限（退化为 T::__init__(a.&, args...) 后由
   flowcheck 调用交验报错，裁决三）。与 check_construct_init_hit 的差别：
   不要求首个非 self 形参——LIFECYCLE_INIT unpack 退化面（位置构造成员直传
   钩子）无需 param1；INIT_ARG 中转退化面（$tmp:U 标注）才需要。 */
int check_init_hook_present(clux_type_t *target) {
  if (!target || clux_type_get_kind(target) != CLUX_TYPE_CLASS ||
      !clux_class_is_method(target, "__init__")) {
    return 0;
  }
  const clux_class_attr_t *attr = clux_class_find_attr(target, "__init__");
  clux_value_t *fn = attr ? attr->value : NULL;
  clux_type_t *ftype = fn ? clux_value_get_type(fn) : NULL;
  if (!ftype || clux_type_get_kind(ftype) != CLUX_TYPE_FUNC ||
      clux_func_param_count(ftype) < 1) {
    return 0;
  }
  clux_type_t *self_param = clux_func_get_param(ftype, 0);
  if (!self_param || clux_type_get_kind(self_param) != CLUX_TYPE_PTR) {
    return 0;
  }
  return 1;
}

/* 构造源 class 字段槽协议判定（#411，§5.16.5-4）：结构化构造源中
   class 类型字段槽只允许两种来源——内层位置构造 .C{...}（经 __init__
   协议交验）或同类型值（经 __init_copy__）；字面异型直通报协议错并给
   指引（§5.16.8-7）。owner 是构造源基准类型（struct）；返回 1=协议
   覆盖（合法形态放行或协议错已报——调用方跳过 safe_cast gap 防双报），
   0=非 class 字段槽（走既有通道）。 */
int check_class_slot_covered(clux_sema_t *sema,
                             clux_type_t *owner,
                             node_t *elem,
                             clux_value_t *value) {
  if (!owner || !elem ||
      node_get_kind(elem) != CLUX_NODE_EXPR_CONSTRUCT_FIELD) {
    return 0;
  }
  node_t *fname = construct_field_node_get_name(elem);
  if (!fname) {
    return 0;
  }
  clux_context_t *ctx = sema->ctx;
  allocator_t *allocator = clux_context_get_allocator(ctx);
  char *fstr = location_get(node_get_location(fname), allocator);
  const clux_struct_field_t *field =
      fstr ? clux_struct_find_field(owner, fstr) : NULL;
  allocator_free(allocator, (void **)&fstr);
  if (!field || !field->type ||
      clux_type_get_kind(field->type) != CLUX_TYPE_CLASS) {
    return 0;
  }
  /* 两合法形态：内层位置构造（经 __init__）；同类型值（经
     __init_copy__）。 */
  node_t *value_node = construct_field_node_get_value(elem);
  if (value_node && node_get_kind(value_node) == CLUX_NODE_EXPR_CONSTRUCT) {
    return 1;
  }
  if (value && !check_is_opaque_value(value) &&
      clux_type_equal(clux_value_get_type(value), field->type)) {
    return 1;
  }
  const char *cname = clux_type_get_name(field->type);
  clux_context_diag(ctx,
                    CLUX_DIAG_ERROR,
                    node_get_location(elem),
                    "class field of type '%s' must be initialized by "
                    "positional construction '%s{...}' or a same-type value",
                    cname ? cname : "<unknown>",
                    cname ? cname : "<unknown>");
  return 1;
}

/* #411：class 位置构造协议交验（§5.16.1-2/§5.16.8-7）——.C{args}
   语义期按 __init__ 签名报个数/类型错（C.__init__(dst, args) 调用
   形态物化归 raii 槽位通道，#413 开 class 门禁）。具名元素与 __init__
   互斥拒绝（与 struct 侧同文案）；不可演算实参不硬报（与
   check_call_value 同则）；无 __init__ 或签名不可解析降级静默
   （未装表/签名异常）。self 是 param 0（合成/显式钩子同协议），
   期待实参个数 = pcount - 1。 */
void check_class_init_protocol(clux_sema_t *sema,
                               clux_type_t *type,
                               node_t *node,
                               clux_value_t **values,
                               size_t elem_count,
                               int anon_slot) {
  clux_context_t *ctx = sema->ctx;
  const char *type_name = clux_type_get_name(type);
  type_name = type_name ? type_name : "<anonymous>";
  const clux_class_attr_t *init_attr = clux_class_find_attr(type, "__init__");
  clux_value_t *fn = init_attr ? init_attr->value : NULL;
  clux_type_t *sig =
      fn && !check_is_opaque_value(fn) ? clux_value_get_type(fn) : NULL;
  int sig_ok = sig && clux_type_get_kind(sig) == CLUX_TYPE_FUNC &&
               clux_func_param_count(sig) >= 1; /* param 0: self 目标位 */
  size_t pcount = sig_ok ? clux_func_param_count(sig) : 0;
  size_t positional = 0;
  int named_rejected = 0;
  for (size_t idx = 0; idx < elem_count; idx++) {
    node_t *elem = construct_node_get_elem(node, idx);
    if (elem && node_get_kind(elem) == CLUX_NODE_EXPR_CONSTRUCT_FIELD) {
      if (anon_slot) {
        /* 匿名槽具名元素（form 4，§5.16.5-6 #413 保留通道）：字段名
           命中 class 字段表 → 静默放行交 raii __init_copy__ 临时三连
           （named 不按 __init__ 签名计数）；未命中报 no field——异型
           匿名隐式构造按 #413 裁决有意删除（struct 侧静默现状留观察，
           class 侧明确报错）。 */
        node_t *fname = construct_field_node_get_name(elem);
        if (fname) {
          allocator_t *allocator = clux_context_get_allocator(ctx);
          char *fstr = location_get(node_get_location(fname), allocator);
          int hit = 0;
          if (fstr) {
            size_t fcount = clux_struct_field_count(type);
            for (size_t fidx = 0; fidx < fcount; fidx++) {
              const clux_struct_field_t *field =
                  clux_struct_get_field(type, fidx);
              if (field && field->name && strcmp(field->name, fstr) == 0) {
                hit = 1;
                break;
              }
            }
            if (!hit) {
              clux_context_diag(ctx,
                                CLUX_DIAG_ERROR,
                                node_get_location(elem),
                                "type '%s' has no field '%s'",
                                type_name,
                                fstr);
            }
            allocator_free(allocator, (void **)&fstr);
          }
        }
        named_rejected = 1; /* 个数检查跳过：named 走三连不计数 */
        continue;
      }
      if (sig_ok) {
        /* 具名元素与钩子互斥（与 struct 侧同文案）。 */
        clux_context_diag(ctx,
                          CLUX_DIAG_ERROR,
                          node_get_location(elem),
                          "cannot construct '%s' with named fields: "
                          "'__init__' is present",
                          type_name);
        named_rejected = 1;
      }
      continue;
    }
    positional++;
    if (!sig_ok || positional >= pcount) {
      continue; /* 超签名的实参归个数控错统一报 */
    }
    if (!values[idx] || check_is_opaque_value(values[idx])) {
      continue; /* 不可演算实参不硬报 */
    }
    clux_type_t *ptype = clux_func_get_param(sig, positional);
    clux_type_t *atype = clux_value_get_type(values[idx]);
    if (!ptype || clux_type_equal(atype, ptype)) {
      continue;
    }
    clux_value_t *gap = check_safe_cast_gap(sema, values[idx], ptype);
    if (gap) {
      const char *pname = clux_type_get_name(ptype);
      const char *aname = clux_type_get_name(atype);
      clux_context_diag(ctx,
                        CLUX_DIAG_ERROR,
                        node_get_location(elem),
                        "constructor argument %zu of class '%s' requires "
                        "type '%s', got '%s'",
                        positional,
                        type_name,
                        pname ? pname : "<unknown>",
                        aname ? aname : "<unknown>");
    }
  }
  /* 具名元素已单独报互斥错（或匿名场景走三连不计数），收尾个数检查
     跳过（避免双报）。 */
  if (sig_ok && !named_rejected && positional != pcount - 1) {
    size_t expect = pcount - 1;
    clux_context_diag(ctx,
                      CLUX_DIAG_ERROR,
                      node_get_location(node),
                      "constructor of class '%s' expects %zu argument%s, "
                      "got %zu",
                      type_name,
                      expect,
                      expect == 1 ? "" : "s",
                      positional);
  }
}

/* ---- 表达式检查（P8：shadow 演算） ---- */

/* 泛型使用点判定：EXPR_SUBSCRIPT 的 base 是泛型定义名。args 是类型
   实参，整树不按值引用检查。 */
int check_is_generic_use(clux_sema_t *sema, node_t *node) {
  node_t *base = subscript_node_get_base(node);
  if (!check_is_name_form(base)) {
    return 0;
  }
  allocator_t *allocator = clux_context_get_allocator(sema->ctx);
  char *name = check_name_of(allocator, base);
  if (!name) {
    return 0;
  }
  int hit = 0;
  for (size_t idx = 0; idx < vec_get_size(sema->generic_defs); idx++) {
    sema_generic_def_t *def =
        (sema_generic_def_t *)vec_get(sema->generic_defs, idx);
    if (def->name && strcmp(def->name, name) == 0) {
      hit = 1;
      break;
    }
  }
  allocator_free(allocator, (void **)&name);
  return hit;
}

/* 名字引用 → 值（借用）：未声明的名字报 diag（P7 通道不变）后降级。 */
clux_value_t *check_lookup_value(clux_sema_t *sema, node_t *node) {
  if (!check_is_name_form(node)) {
    return NULL;
  }
  clux_context_t *ctx = sema->ctx;
  allocator_t *allocator = clux_context_get_allocator(ctx);
  char *name = check_name_of(allocator, node);
  /* T2.2 登记点（US202612180001 D4 typecheck 行）：名字解析统一通道
     ——帧内非局部名（DFA 未命中，遮蔽局部 var 不登记）按当前函数 id
     登引用边，命中本帧形参表走 use_mark_param（形参未读候选）；模块级
     名字（无帧）登记模块级引用（活根候选——全局 var init/模块语句
     引用即死闭包活根源）。类型名走 check_type_find 不经此处；登记
     失败静默（统一通道 OOM panic，防御路径不失败管线）。 */
  if (name && sema->uses && !check_dfa_find(sema, name)) {
    if (sema->use_func_id) {
      int is_param = 0;
      for (size_t pidx = 0; sema->use_params &&
                             pidx < vec_get_size(sema->use_params);
           pidx++) {
        if (strcmp((const char *)vec_get(sema->use_params, pidx), name) == 0) {
          is_param = 1;
          break;
        }
      }
      if (is_param) {
        (void)use_mark_param(sema->uses, sema->use_func_id, name);
      } else {
        /* callee=被解析实体 id（D4 键协议）：typecheck 位于 mount 取号
           之后，调用边须落不动点 id 条目（树上 id 叶消费面按 $f$N 查
           询）——key 纯查询 resolve（顶层 plain 函数键即源码名），嵌套
           /未取号形态 miss 落原名条目（树上查询 miss = 漏报方向保守
           安全，不误剪实体由 install 声明建项+alias 归并兜底）。 */
        const char *entity =
            sema_fixpoint_func_id_by_key(&sema->fixpoint, name);
        if (!entity) {
          entity = name;
        }
        (void)use_mark_use(sema->uses, sema->use_func_id, entity);
      }
    } else {
      const char *entity =
          sema_fixpoint_func_id_by_key(&sema->fixpoint, name);
      if (!entity) {
        entity = name;
      }
      (void)use_mark_use(sema->uses, NULL, entity);
    }
  }
  clux_value_t *found =
      name ? clux_scope_get(clux_context_get_scope(ctx), name) : NULL;
  /* '_' 丢弃绑定不可读取（纯 '=' 赋值目标在 EXPR_ASSIGN 通道拦截，
     不经此处）。 */
  if (name && strcmp(name, "_") == 0) {
    clux_context_diag(ctx,
                      CLUX_DIAG_ERROR,
                      node_get_location(node),
                      "cannot read discard binding '_'");
    allocator_free(allocator, (void **)&name);
    return NULL;
  }
  /* comptime 常量的真值在 const_defs 表（walk 期 CTFE 求值）——scope
     里 P7 预扫描登记的是 error 占位 shadow。占位命中常量表时按 kind
     物化对应类型的 shadow 参与演算，引用点类型可演算（普通 var 占位
     不在表，不受影响）。 */
  if (name && found && clux_value_is_shadow(found) &&
      clux_type_get_kind(clux_value_get_type(found)) == CLUX_TYPE_ERROR) {
    for (size_t idx = 0; idx < vec_get_size(sema->const_defs); idx++) {
      sema_const_def_t *def =
          (sema_const_def_t *)vec_get(sema->const_defs, idx);
      if (def->name && strcmp(def->name, name) == 0) {
        clux_type_t *type =
            def->value.kind == SEMA_CONST_BOOL
                ? clux_context_builtin_type(ctx, CLUX_TYPE_BOOL)
                : (def->value.type_name
                       ? check_type_find(sema, def->value.type_name)
                       : NULL);
        found = type ? clux_context_create_shadow_value(ctx, type) : NULL;
        break;
      }
    }
  }
  /* P10：DFA 消费点——名字引用命中未赋条目即报（§8.6）。 */
  check_dfa_consume(sema, node, name);
  if (name && !found) {
    clux_context_diag(ctx,
                      CLUX_DIAG_ERROR,
                      node_get_location(node),
                      "undefined name '%s'",
                      name);
  }
  allocator_free(allocator, (void **)&name);
  return found;
}

/* ---- T1.7 跨模块符号解析（US202612160001，delta-spec §5.21） ---- */

/* `mod::name` 左名路由：left 为名字形态且当前 scope 链未命中（clux_
   scope_get 沿 parent 链遮蔽语义——本地遮蔽优先）时查 context 模块表；
   命中返回模块，否则 NULL（调用方回落原 `::` 通道：类型静态成员等）。 */
clux_module_t *check_module_of_name(clux_sema_t *sema, node_t *node) {
  if (!check_is_name_form(node)) {
    return NULL;
  }
  clux_context_t *ctx = sema->ctx;
  allocator_t *allocator = clux_context_get_allocator(ctx);
  char *name = check_name_of(allocator, node);
  clux_module_t *module =
      name && !clux_scope_get(clux_context_get_scope(ctx), name)
          ? clux_context_get_module(ctx, name)
          : NULL;
  allocator_free(allocator, (void **)&name);
  return module;
}

/* 模块成员取值（exports 门禁，rule 4）：globals 命中判存在、exports
   判导出——未导出/不存在按 delta-spec §5.21 英文诊断；命中经模块
   scope 直取值（值本体由生产方 sema 管线登记，拓扑序保证存活）。
   不做 DFA 消费——外部模块名与本地 DFA 表无涉。right 须名字形态。 */
clux_value_t *check_module_member_value(clux_sema_t *sema,
                                        clux_module_t *module,
                                        node_t *member_node) {
  if (!module || !check_is_name_form(member_node)) {
    return NULL;
  }
  clux_context_t *ctx = sema->ctx;
  allocator_t *allocator = clux_context_get_allocator(ctx);
  char *member = check_name_of(allocator, member_node);
  clux_value_t *result = NULL;
  if (member) {
    int in_globals = 0;
    int exported = 0;
    vec_t *globals = clux_module_get_globals(module);
    for (size_t idx = 0; idx < vec_get_size(globals); idx++) {
      if (strcmp((const char *)vec_get(globals, idx), member) == 0) {
        in_globals = 1;
        break;
      }
    }
    vec_t *exports = clux_module_get_exports(module);
    for (size_t idx = 0; idx < vec_get_size(exports); idx++) {
      if (strcmp((const char *)vec_get(exports, idx), member) == 0) {
        exported = 1;
        break;
      }
    }
    if (!in_globals) {
      clux_context_diag(ctx,
                        CLUX_DIAG_ERROR,
                        node_get_location(member_node),
                        "module '%s' has no symbol '%s'",
                        clux_module_get_name(module),
                        member);
    } else if (!exported) {
      clux_context_diag(ctx,
                        CLUX_DIAG_ERROR,
                        node_get_location(member_node),
                        "symbol '%s' is not exported by module '%s'",
                        member,
                        clux_module_get_name(module));
    } else {
      result = clux_scope_get(clux_module_get_scope(module), member);
      if (!result) {
        clux_context_diag(ctx,
                          CLUX_DIAG_ERROR,
                          node_get_location(member_node),
                          "module '%s' has no symbol '%s'",
                          clux_module_get_name(module),
                          member);
      }
    }
  }
  allocator_free(allocator, (void **)&member);
  return result;
}

/* as 转换：目标类型按类型位置求值后经引擎 cast 槽位。 */
clux_value_t *check_cast_value(clux_sema_t *sema,
                               clux_value_t *value,
                               node_t *type_node,
                               node_t *node) {
  clux_type_t *target = check_type_eval(sema, type_node, 1);
  if (!target || !value) {
    return NULL;
  }
  return clux_context_cast(sema->ctx, value, target, node_get_location(node));
}

/* 批C-3 签名清除（5.17.1 规则9，用例2）：*out T 形参 + TDZ 目标实参
   （取址轨——x.&；#out 委托轨已随内建删除，US202612150001 R3——残余
   '#out' 在本层前方已走 unknown-builtin 诊断，不进清除通道）→
   实参演算前置位本层 DFA 条目。时序即解法（与 flowcheck 帧表清除双层
   同款）：x.& 的操作数叶消费检查（check_dfa_consume）发生在 check_expr
   实参演算中，置位先行则天然无报错，无需豁免机制。只看签名零函数体
   回溯；模块级 var 无 DFA 条目天然不适用；裸名形态不置位（普通值裸传
   *out 是类型层错误，转传履行的帧表侧由 flowcheck guard 承载）。 */
void check_out_signature_clear(clux_sema_t *sema,
                               clux_type_t *param,
                               node_t *arg) {
  if (!clux_type_is_out_qualified(param)) {
    return;
  }
  node_t *target = NULL;
  if (node_get_kind(arg) == CLUX_NODE_EXPR_BINARY &&
      !binary_node_get_right(arg)) {
    allocator_t *allocator = clux_context_get_allocator(sema->ctx);
    char *op = check_name_of(allocator, binary_node_get_symbol(arg));
    int is_addr = op && strcmp(op, ".&") == 0;
    allocator_free(allocator, (void **)&op);
    node_t *left = binary_node_get_left(arg);
    if (is_addr && check_is_name_form(left)) {
      target = left;
    }
  }
  if (!target) {
    return;
  }
  allocator_t *allocator = clux_context_get_allocator(sema->ctx);
  char *name = check_name_of(allocator, target);
  if (name) {
    sema_dfa_entry_t *entry = check_dfa_find(sema, name);
    if (entry && !entry->assigned) {
      entry->assigned = 1;
    }
    allocator_free(allocator, (void **)&name);
  }
}

/* 调用点签名交验（§8.8 P8）：engine invoke 对 shadow 实参跳过 type_equal，
   类型比对由这里全量完成——个数与消息均与 func.c invoke 一致。个数错/
   类型错报 diag 后降级；校验通过产出返回类型 shadow（不执行函数体）。 */
clux_value_t *check_call_value(clux_sema_t *sema,
                               node_t *node,
                               clux_value_t *callee,
                               clux_value_t **argv,
                               size_t argc) {
  if (!callee ||
      clux_type_get_kind(clux_value_get_type(callee)) != CLUX_TYPE_FUNC) {
    return NULL; /* 模板/类型/占位 callee：推导随实例化通道（P8+） */
  }
  clux_context_t *ctx = sema->ctx;
  clux_type_t *ftype = clux_value_get_type(callee);
  size_t pcount = clux_func_param_count(ftype);
  /* US202612170002 T2.2：variadic func（extern cfunc 尾参孤立 `...`）
     允许超额实参，不足仍报错；逐位交验只覆盖定参位。 */
  int variadic = clux_func_is_variadic(ftype) ? 1 : 0;
  if (argc < pcount || (argc > pcount && !variadic)) {
    clux_context_diag(ctx,
                      CLUX_DIAG_ERROR,
                      node_get_location(node),
                      variadic
                          ? "function expects at least %zu argument%s, got %zu"
                          : "function expects %zu argument%s, got %zu",
                      pcount,
                      pcount == 1 ? "" : "s",
                      argc);
    return NULL;
  }
  for (size_t idx = 0; idx < pcount; idx++) {
    clux_value_t *arg = argv[idx];
    if (!arg || check_is_opaque_value(arg)) {
      continue; /* 不可演算实参不硬报 */
    }
    clux_type_t *ptype = clux_func_get_param(ftype, idx);
    clux_type_t *atype = clux_value_get_type(arg);
    /* 异型实参命中单参 __init__ 隐式构造（raii args plan 名字 callee 直调
       退化面内）免报；member call/__call__ 派发点不退不放行；
       *out T → *T 规则10 降级门放行（US202612150001）。 */
    if (!ptype || (!clux_type_equal(atype, ptype) &&
                   !check_out_downgrade_ok(atype, ptype) &&
                   !check_implicit_init_hit(
                       ptype, atype, call_node_get_arg(node, idx)))) {
      const char *pname = ptype ? clux_type_get_name(ptype) : NULL;
      const char *aname = clux_type_get_name(atype);
      clux_context_diag(ctx,
                        CLUX_DIAG_ERROR,
                        node_get_location(node),
                        "function argument %zu requires type '%s', got '%s'",
                        idx,
                        pname ? pname : "<unknown>",
                        aname ? aname : "<unknown>");
      return NULL;
    }
  }
  clux_type_t *rtype = clux_func_get_return_type(ftype);
  if (!rtype || !clux_type_is_seal(rtype)) {
    return NULL; /* void/未定局返回类型：调用结果不可用 */
  }
  return clux_context_create_shadow_value(ctx, rtype);
}

/* 方法调用 a.b(args) 的静态推断（与 exec/call.c 的 exec_member_call 同构，
   白皮书 §3.5.1：实例调用是 T::b(a, args) 的语法糖）。检查通道：
   receiver 经 check_expr 演算；ptr 接收者 deref 作查找通道（argv[0] 仍
   用原接收者）；qualifier unwrap 后查 struct 方法名单——可演算的
   STRUCT 接收者无此方法报 diag（消息与 exec 逐字一致）；非 struct /
   不可演算形态降级 NULL（P9 不硬报未知形态）。receiver 前置为第一
   实参（值接收者产 *T shadow，指针接收者原样），self 形参经 safe_cast
   兼容判定（*T 对 *const T 协变放行），其余实参严格判等（与
   check_call_value 同规则）。 */
clux_value_t *check_member_call_value(clux_sema_t *sema, node_t *node) {
  node_t *callee_node = call_node_get_callee(node);
  node_t *receiver_node = binary_node_get_left(callee_node);
  node_t *name_node = binary_node_get_right(callee_node);
  const location_t *op_loc =
      node_get_location(binary_node_get_symbol(callee_node));
  clux_context_t *ctx = sema->ctx;
  allocator_t *allocator = clux_context_get_allocator(ctx);
  clux_value_t *receiver = check_expr(sema, receiver_node);
  if (check_is_real_error(receiver)) {
    return receiver;
  }
  if (!receiver || check_is_opaque_value(receiver)) {
    return NULL; /* 接收者不可演算：整调用降级 */
  }
  /* 类型结果表锚点：receiver 自身类型（T9 mount 固化消费——按原 receiver
     形态判定值/指针通道，PTR deref/值取址在固化侧自做）。 */
  sema_record_node_type(sema, receiver_node, clux_value_get_type(receiver));
  if (!name_node || node_get_kind(name_node) != CLUX_NODE_LITERAL_IDENTIFIER) {
    return NULL; /* 非 name 形态方法名（P9 不硬报） */
  }
  char *name = location_get(node_get_location(name_node), allocator);
  /* 批F-3（#402）：闭包实例调用（closure 退化形 c.$callee(c.$env, args)）实参
     站到位目标位——receiver 是 FUNC 钩子签名时构造实参按形参下标判位
     （实参 0 为 $env 借用，与形参 0 同为 $env，下标对齐，raii arg_base=1
     同构）。 */
  clux_type_t *closure_ftype =
      name && strcmp(name, "$callee") == 0 &&
              clux_type_get_kind(clux_value_get_type(receiver)) ==
                  CLUX_TYPE_FUNC
          ? clux_value_get_type(receiver)
          : NULL;
  size_t argc = call_node_get_arg_count(node);
  clux_value_t **argv =
      argc ? allocator_alloc(allocator, argc * sizeof(clux_value_t *)) : NULL;
  for (size_t idx = 0; idx < argc; idx++) {
    node_t *arg_node = call_node_get_arg(node, idx);
    clux_type_t *param =
        closure_ftype && idx < clux_func_param_count(closure_ftype)
            ? clux_func_get_param(closure_ftype, idx)
            : NULL;
    if (param && arg_node &&
        node_get_kind(arg_node) == CLUX_NODE_EXPR_CONSTRUCT) {
      sema->construct_slot_target = param;
    }
    argv[idx] = check_expr(sema, arg_node);
    sema->construct_slot_target = NULL; /* 捕获即清——逐实参独立判位 */
  }
  clux_value_t *arg_error = NULL;
  for (size_t idx = 0; idx < argc; idx++) {
    if (check_is_real_error(argv[idx])) {
      arg_error = argv[idx];
      break;
    }
  }
  if (arg_error) {
    allocator_free(allocator, (void **)&name);
    allocator_free(allocator, (void **)&argv);
    return arg_error; /* 实参错误按序传播（receiver 已先行检查） */
  }
  /* 指针接收者先 deref 产 base 作查找通道（与 exec 同构：argv[0] 仍用
     原接收者，deref 只管名单查找）。 */
  clux_value_t *lookup = receiver;
  if (clux_type_get_kind(clux_value_get_type(receiver)) == CLUX_TYPE_PTR) {
    lookup = clux_context_deref(ctx, receiver, op_loc);
    if (check_is_real_error(lookup)) {
      allocator_free(allocator, (void **)&name);
      allocator_free(allocator, (void **)&argv);
      return lookup;
    }
  }
  clux_type_t *receiver_type = clux_type_unwrap(clux_value_get_type(lookup));
  if (!receiver_type) {
    receiver_type = clux_value_get_type(lookup);
  }
  clux_value_t *result = NULL;
  do {
    if (clux_type_get_kind(receiver_type) != CLUX_TYPE_STRUCT &&
        clux_type_get_kind(receiver_type) != CLUX_TYPE_CLASS) {
      break; /* 非 struct/class 接收者降级（namespace/内建形态 P9 不硬报） */
    }
    /* #412 可见性门：class 私有方法（含合成钩子）类外调用报 private。 */
    clux_value_t *gate =
        check_class_visibility_gate(sema, receiver_type, name, op_loc);
    if (gate) {
      result = gate;
      break;
    }
    /* __deref__/__const_deref__ 魔法方法链影子回退（§3.15.5，与 exec
       同构）：方法名单 miss 时沿链推进视图，命中视图成为新 receiver；
       链断（NULL）保留 miss，链上硬错误优先传播。 */
    if (!check_magic_is_method(receiver_type, name)) {
      clux_value_t *target = check_magic_walk(
          sema, lookup, check_magic_accept_method, name, op_loc);
      if (target && !check_is_real_error(target)) {
        receiver = target; /* argv[0] 影子换链产物（下方 *T 重建） */
        lookup = target;
        receiver_type = clux_type_unwrap(clux_value_get_type(lookup));
        if (!receiver_type) {
          receiver_type = clux_value_get_type(lookup);
        }
      } else if (target) {
        result = target; /* 链上硬错误优先传播 */
        break;
      }
    }
    if (!check_magic_is_method(receiver_type, name)) {
      const char *type_name = clux_type_get_name(receiver_type);
      clux_context_diag(ctx,
                        CLUX_DIAG_ERROR,
                        op_loc,
                        "type '%s' has no method '%s'",
                        type_name ? type_name : "<unknown>",
                        name);
      break;
    }
    clux_value_t *method =
        clux_context_class_attr(ctx, receiver_type, name, op_loc);
    if (check_is_real_error(method)) {
      result = method;
      break;
    }
    /* receiver 前置为一般首参：值接收者产 *T shadow，指针接收者原样。 */
    clux_value_t *first = receiver;
    if (clux_type_get_kind(clux_value_get_type(receiver)) != CLUX_TYPE_PTR) {
      first = clux_context_create_shadow_value(
          ctx, clux_context_get_ptr_type(ctx, clux_value_get_type(receiver)));
    }
    clux_type_t *ftype = clux_value_get_type(method);
    size_t pcount = clux_func_param_count(ftype);
    if (argc + 1 != pcount) {
      clux_context_diag(ctx,
                        CLUX_DIAG_ERROR,
                        node_get_location(node),
                        "function expects %zu argument%s, got %zu",
                        pcount,
                        pcount == 1 ? "" : "s",
                        argc + 1);
      break;
    }
    /* self 形参安全转换兼容判定（*T 对 *const T 协变放行），失败消息
       与运行期 safe_cast 一致。 */
    clux_type_t *self_param = clux_func_get_param(ftype, 0);
    if (self_param) {
      clux_value_t *gap = check_safe_cast_gap(sema, first, self_param);
      if (gap) {
        result = gap;
        break;
      }
    }
    /* 其余实参严格判等（与 check_call_value 同规则，锚定形参 idx+1；
       *out T → *T 规则10 降级门放行，US202612150001）。 */
    int mism = 0;
    for (size_t idx = 0; idx < argc; idx++) {
      clux_value_t *arg = argv[idx];
      if (!arg || check_is_opaque_value(arg)) {
        continue; /* 不可演算实参不硬报 */
      }
      clux_type_t *ptype = clux_func_get_param(ftype, idx + 1);
      clux_type_t *atype = clux_value_get_type(arg);
      if (!ptype || (!clux_type_equal(atype, ptype) &&
                     !check_out_downgrade_ok(atype, ptype))) {
        const char *pname = ptype ? clux_type_get_name(ptype) : NULL;
        const char *aname = clux_type_get_name(atype);
        clux_context_diag(ctx,
                          CLUX_DIAG_ERROR,
                          node_get_location(node),
                          "function argument %zu requires type '%s', got '%s'",
                          idx + 1,
                          pname ? pname : "<unknown>",
                          aname ? aname : "<unknown>");
        mism = 1;
        break;
      }
    }
    if (mism) {
      break;
    }
    clux_type_t *rtype = clux_func_get_return_type(ftype);
    if (!rtype || !clux_type_is_seal(rtype)) {
      break; /* void/未定局返回类型：调用结果不可用 */
    }
    result = clux_context_create_shadow_value(ctx, rtype);
  } while (0);
  allocator_free(allocator, (void **)&name);
  allocator_free(allocator, (void **)&argv);
  return result;
}

/* __call__ 调用魔法影子检查（白皮书 §3.15.2，与 exec_magic_call 同构）：
   callee 类型 qualifier unwrap 后为带 __call__ 的 struct 时交验钩子签名
   ——callee 前置为 self（值形态产 *T shadow），个数锚定
   argc+1，self 经 check_safe_cast_gap（const 接收者产 *const T 对 *T
   self 被协变方向拒绝），其余实参严格判等（锚定 idx+1），返回 seal
   rtype shadow。指针形态 callee（*T）不自动解引用派发（魔法方法严格
   适用 struct 本体），与其他非 struct 形态一同返回 NULL 降级
   check_call_value（struct callee 非 FUNC 在彼处沉默，通道互不干扰）。 */
clux_value_t *check_magic_call_value(clux_sema_t *sema,
                                     node_t *node,
                                     clux_value_t *callee,
                                     clux_value_t **argv,
                                     size_t argc) {
  if (!callee || check_is_opaque_value(callee)) {
    return NULL; /* callee 不可演算：整调用降级 */
  }
  clux_context_t *ctx = sema->ctx;
  clux_type_t *callee_type = clux_type_unwrap(clux_value_get_type(callee));
  if (!callee_type) {
    callee_type = clux_value_get_type(callee);
  }
  if (!callee_type || !check_magic_is_host(callee_type)) {
    return NULL; /* 函数值/闭包等可调用形态不归魔法派发；*T 指针形态
                    不自动解引用（魔法方法严格适用宿主本体） */
  }
  if (!check_magic_is_method(callee_type, "__call__")) {
    return NULL; /* 无钩子：降级原调用通道（非 FUNC callee 维持沉默） */
  }
  clux_value_t *method = clux_context_class_attr(
      ctx, callee_type, "__call__", node_get_location(node));
  if (check_is_real_error(method)) {
    return method;
  }
  /* callee 前置为 self：值形态产 *T shadow，指针原样。 */
  clux_value_t *first = callee;
  if (clux_type_get_kind(clux_value_get_type(callee)) != CLUX_TYPE_PTR) {
    first = clux_context_create_shadow_value(
        ctx, clux_context_get_ptr_type(ctx, clux_value_get_type(callee)));
  }
  clux_type_t *ftype = clux_value_get_type(method);
  size_t pcount = clux_func_param_count(ftype);
  if (argc + 1 != pcount) {
    clux_context_diag(ctx,
                      CLUX_DIAG_ERROR,
                      node_get_location(node),
                      "function expects %zu argument%s, got %zu",
                      pcount,
                      pcount == 1 ? "" : "s",
                      argc + 1);
    return NULL;
  }
  /* self 形参安全转换兼容判定（与 check_member_call_value 同款）。 */
  clux_type_t *self_param = clux_func_get_param(ftype, 0);
  if (self_param) {
    clux_value_t *gap = check_safe_cast_gap(sema, first, self_param);
    if (gap) {
      return gap;
    }
  }
  /* 其余实参严格判等（与 check_call_value 同规则，锚定形参 idx+1；
     *out T → *T 规则10 降级门放行，US202612150001）。 */
  for (size_t idx = 0; idx < argc; idx++) {
    clux_value_t *arg = argv[idx];
    if (!arg || check_is_opaque_value(arg)) {
      continue; /* 不可演算实参不硬报 */
    }
    clux_type_t *ptype = clux_func_get_param(ftype, idx + 1);
    clux_type_t *atype = clux_value_get_type(arg);
    if (!ptype || (!clux_type_equal(atype, ptype) &&
                   !check_out_downgrade_ok(atype, ptype))) {
      const char *pname = ptype ? clux_type_get_name(ptype) : NULL;
      const char *aname = clux_type_get_name(atype);
      clux_context_diag(ctx,
                        CLUX_DIAG_ERROR,
                        node_get_location(node),
                        "function argument %zu requires type '%s', got '%s'",
                        idx + 1,
                        pname ? pname : "<unknown>",
                        aname ? aname : "<unknown>");
      return NULL;
    }
  }
  clux_type_t *rtype = clux_func_get_return_type(ftype);
  if (!rtype || !clux_type_is_seal(rtype)) {
    return NULL; /* void/未定局返回类型：调用结果不可用 */
  }
  return clux_context_create_shadow_value(ctx, rtype);
}
