/* 语义期收尾挂载器（US202611280001 T7a，delta-design 2.11）：
   check-1 成功后对固化树一次性先序遍历——
   - STMT_VAR TYPE 槽缺失回填（§2.8 显式化）： VALUE 字面量形态
     （布尔=bool；带后缀数值以后缀定类型；无后缀整数默认 i32 且 VALUE
     文本补 i32 后缀；构造值取构造点名）优先，兜底查 check-1 类型
     结果表（sema_get_node_type），具名类型原名即 id 顺带登记进
     不动点表；func 类型不强填（签名无名字形态可渲染，§2.8 边界）；
   - 函数定义名挂 $f$N：具名 + 有体 + 非合成名（$ 前缀/中缀属
     T4 实例名与内部合成名，跳过）；键为结构化路径键（帧前缀+名，
     块帧带单调序号消歧——同源码 → 同键 → 同 id）；无体前向声明壳
     未 seal 不挂载（引用点保持原名，与输出期展示名天然一致）；
   - CALL callee 裸名按作用域栈解析命中函数绑定 → 换 id 叶；命中
     变量遮蔽/未命中/synthetic 名 → 不动（未命中的合法场景 = 前向
     声明引用，原名与输出期展示名一致）；
   - struct 帧（T9，N4 调用点固化路线 A）：STMT_STRUCT push 帧
     prefix=struct 名 → 方法键带类型限定 "S.m"（跨类型同名方法不
     撞 id）；成员调用 s.m(args) 在此固化——check-1 类型表对原树
     有效（克隆链断绝后 N4 内无法判定，故前移），receiver 类型
     unwrap（指针取 base）为 STRUCT 且名字在 method 名单（check-1
     已 install 三表）时改写为普通调用：callee 换方法 id 叶（同
     "S.m" 键幂等取号）、receiver 前置首参（值接收者包 .& 后缀
     binary，指针原样——exec_member_call 同判据）；func 值字段
     调用/非 struct 接收者/"::" 命名空间形态不走本糖，保持原样。
   id 叶形态沿 pa_ident_leaf：文本进 sema mount_arena（树上 loc
   offset 指向该文本，pass arena 在链交替中被销毁，须跨 pass 存活
   至输出期）、synthetic loc、unparse 按区间原文输出、check '$'
   豁免。被换下的旧叶成孤儿，内存归本 pass arena（门面 free no-op），
   随 arena destroy 批量释放。 */
#include "sema/sema_internal.h"

#include <stdio.h>
#include <string.h>

#include "engine/ptr.h"
#include "engine/qualifier.h"
#include "engine/struct.h"
#include "engine/type.h"
#include "parser/node_binary.h"
#include "parser/node_call.h"
#include "parser/node_construct.h"
#include "parser/node_func_capture.h"
#include "parser/node_func_decl.h"
#include "parser/node_func_param.h"
#include "parser/node_stmt_func.h"
#include "parser/node_stmt_struct.h"
#include "parser/node_stmt_var.h"
#include "parser/node_struct_decl.h"
#include "parser/node_symbol.h"

/* 帧绑定：name 为作用域内可见名（pass arena 持有）；func_id 非空
   = 函数定义绑定（callee 解析命中即换 id 叶），NULL = 变量/形参
   遮蔽绑定（同名函数被内层变量遮蔽时 callee 不改写）。 */
typedef struct {
  char *name;
  const char *func_id;
} mnt_binding_t;

/* 作用域帧：prefix 为本帧内函数的结构化路径键前缀；bindings 为
   mnt_binding_t*（vec 外壳经 arena 门面，条目文本进 pass arena，
   随 arena destroy 批量释放，不逐条销毁）。 */
typedef struct {
  char *prefix;
  vec_t *bindings;
} mnt_frame_t;

typedef struct {
  pass_ctx_t *ctx;
  clux_sema_t *sema;
  sema_fixpoint_t *fp;
  allocator_t *channel; /* 本 pass arena 门面：节点/vec 分配 */
  allocator_t *scratch; /* engine allocator：location_get 临时文本 */
  vec_t *frames;        /* mnt_frame_t* */
  size_t scope_seq;     /* 块帧序号：键路径消歧（同级兄弟块同名函数） */
  int failed;
} mnt_env_t;

/* 名字形态：无孩子 SYMBOL / LITERAL_IDENTIFIER 叶（与
   phase_a_is_name_form 同判据）。 */
static int mnt_is_name_form(node_t *node) {
  return node && vec_get_size(node_get_children(node)) == 0 &&
         (node_get_kind(node) == CLUX_NODE_SYMBOL ||
          node_get_kind(node) == CLUX_NODE_LITERAL_IDENTIFIER);
}

static void *mnt_alloc(mnt_env_t *m, size_t size) {
  return pass_arena_alloc(m->ctx->arena, size);
}

/* pass arena 上字符串副本（含 NUL）。 */
static char *mnt_text(mnt_env_t *m, const char *text, size_t len) {
  char *out = mnt_alloc(m, len + 1);
  if (out) {
    memcpy(out, text, len + 1);
  }
  return out;
}

/* 结构化路径键：模块帧 prefix 为空 → 键即名；嵌套帧 prefix + "." +
   name（"." 分隔与块帧 "bN" 后缀共同保证同级兄弟块同名函数不撞键）。
   上限 512：名字/前缀由源码规模约束，超限按失败处理（防截断撞键）。 */
static char *mnt_join_key(mnt_env_t *m, const char *prefix, const char *name) {
  size_t prefix_len = prefix ? strlen(prefix) : 0;
  size_t name_len = strlen(name);
  size_t sep = prefix_len ? 1 : 0;
  if (prefix_len + sep + name_len + 1 > 512) {
    return NULL;
  }
  char *key = mnt_alloc(m, prefix_len + sep + name_len + 1);
  if (!key) {
    return NULL;
  }
  snprintf(key,
           prefix_len + sep + name_len + 1,
           "%s%s%s",
           prefix ? prefix : "",
           sep ? "." : "",
           name);
  return key;
}

static int mnt_push_frame(mnt_env_t *m, const char *prefix) {
  mnt_frame_t *frame = mnt_alloc(m, sizeof(mnt_frame_t));
  if (!frame) {
    return -1;
  }
  frame->prefix =
      mnt_text(m, prefix ? prefix : "", prefix ? strlen(prefix) : 0);
  frame->bindings = create_vec(m->channel);
  if (!frame->prefix || !frame->bindings) {
    return -1;
  }
  vec_push(m->frames, frame);
  return 0;
}

static void mnt_pop_frame(mnt_env_t *m) {
  vec_pop(m->frames); /* 帧本体/绑定随 arena 批量释放 */
}

static mnt_frame_t *mnt_top_frame(mnt_env_t *m) {
  size_t size = vec_get_size(m->frames);
  return size ? (mnt_frame_t *)vec_get(m->frames, size - 1) : NULL;
}

static int mnt_register(mnt_env_t *m, const char *name, const char *func_id) {
  mnt_frame_t *frame = mnt_top_frame(m);
  if (!frame) {
    return -1;
  }
  mnt_binding_t *binding = mnt_alloc(m, sizeof(mnt_binding_t));
  if (!binding) {
    return -1;
  }
  binding->name = mnt_text(m, name, strlen(name));
  binding->func_id = func_id;
  if (!binding->name) {
    return -1;
  }
  vec_push(frame->bindings, binding);
  return 0;
}

/* 自栈顶向下解析名字（内层遮蔽外层）；返回命中函数绑定的 id，
   命中遮蔽绑定/未命中返回 NULL。 */
static const char *mnt_resolve(mnt_env_t *m, const char *name) {
  for (size_t f = vec_get_size(m->frames); f-- > 0;) {
    mnt_frame_t *frame = (mnt_frame_t *)vec_get(m->frames, f);
    for (size_t b = vec_get_size(frame->bindings); b-- > 0;) {
      mnt_binding_t *binding = (mnt_binding_t *)vec_get(frame->bindings, b);
      if (strcmp(binding->name, name) == 0) {
        return binding->func_id;
      }
    }
  }
  return NULL;
}

static int mnt_visit(mnt_env_t *m, node_t *node);

static int mnt_visit_children(mnt_env_t *m, node_t *node) {
  size_t count = vec_get_size(node_get_children(node));
  for (size_t idx = 0; idx < count; idx++) {
    if (mnt_visit(m, node_get_child(node, idx)) != 0) {
      return -1;
    }
  }
  return 0;
}

/* 名字叶文本读取（scratch 通道，调用方负责释放）。 */
static char *mnt_leaf_text(mnt_env_t *m, node_t *leaf) {
  return location_get(node_get_location(leaf), m->scratch);
}

/* 用户源码名判定：名字形态 + 文本不含 '$'（synthetic 实例名/内部
   合成名跳过挂载——$ 是合成名通道，语义上已属内部 id 体系）。 */
static int mnt_is_plain_name(mnt_env_t *m, node_t *leaf) {
  if (!mnt_is_name_form(leaf)) {
    return 0;
  }
  char *text = mnt_leaf_text(m, leaf);
  if (!text) {
    return 0;
  }
  int plain = strchr(text, '$') == NULL;
  allocator_free(m->scratch, (void **)&text);
  return plain;
}

/* CALL callee 裸名改写：命中函数绑定换 id 叶，其余不动。 */
static void mnt_rewrite_callee(mnt_env_t *m, node_t *node) {
  node_t *callee = call_node_get_callee(node);
  if (!callee || !mnt_is_name_form(callee)) {
    return;
  }
  char *text = mnt_leaf_text(m, callee);
  if (!text) {
    m->failed = 1;
    return;
  }
  if (strchr(text, '$') == NULL) {
    const char *id = mnt_resolve(m, text);
    if (id) {
      node_t *leaf =
          pa_ident_leaf(m->ctx, m->channel, id, node_get_location(callee));
      if (!leaf) {
        m->failed = 1;
      } else {
        call_node_set_callee(node, leaf);
      }
    }
  }
  allocator_free(m->scratch, (void **)&text);
}

/* SYMBOL 叶（pa_ident_leaf 同款通道协议，kind 换 SYMBOL）：文本进
   sema mount_arena（树上 loc 借用跨 pass 存活）+ synthetic loc。
   返回 NULL = 分配失败。 */
static node_t *
mnt_symbol_leaf(mnt_env_t *m, const char *text, const location_t *ref) {
  pass_arena_t *text_arena = (m->ctx->sema && m->ctx->sema->mount_arena)
                                 ? m->ctx->sema->mount_arena
                                 : m->ctx->arena;
  size_t len = strlen(text);
  char *owned = pass_arena_alloc(text_arena, len + 1);
  node_t *node = owned ? create_symbol_node(m->channel) : NULL;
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

/* 成员方法调用固化（T9 路线 A，N4 前移）：callee 为 "." binary（左
   receiver、右方法名叶）且 receiver 类型（check-1 结果表，本 pass
   输入 = phase_a 原树指针有效）unwrap 后为 struct、方法名在 method
   名单（check-1 已 install 三表）→ 改写为普通调用：callee 换方法
   id 叶（键 "S.m" 与方法本体挂载键同源，sema_fixpoint_func_id 幂等
   ——先遇调用点后遇本体同号）、receiver 前置首参。self 形态判据与
   exec_member_call 对齐：值接收者包 .&（后缀 binary 无右叶），指针
   接收者原样。非方法形态（func 值字段/attribute/非 struct 接收者/
   "::" 命名空间/合成方法名）不动——func 值字段调用落通用 callee
   求值路径，合成名（$）方法随 T4 实例化通道，本体不挂载（plain
   判定对偶），固化反致调用点与本体脱钩。 */
static void mnt_fix_member_call(mnt_env_t *m, node_t *node) {
  node_t *callee = call_node_get_callee(node);
  if (!callee || node_get_kind(callee) != CLUX_NODE_EXPR_BINARY) {
    return;
  }
  node_t *receiver = binary_node_get_left(callee);
  node_t *symbol = binary_node_get_symbol(callee);
  node_t *method_ref = binary_node_get_right(callee);
  if (!receiver || !symbol ||
      node_get_kind(method_ref) != CLUX_NODE_LITERAL_IDENTIFIER) {
    return;
  }
  /* 只处理 "."："::" 命名空间访问同形，文本判别。 */
  char *op = mnt_leaf_text(m, symbol);
  if (!op) {
    m->failed = 1;
    return;
  }
  int is_member = strcmp(op, ".") == 0;
  allocator_free(m->scratch, (void **)&op);
  if (!is_member) {
    return;
  }
  char *mname = mnt_leaf_text(m, method_ref);
  if (!mname) {
    m->failed = 1;
    return;
  }
  if (strchr(mname, '$') != NULL) {
    allocator_free(m->scratch, (void **)&mname);
    return; /* 合成方法名：本体不挂载，保持原样 */
  }
  /* receiver 类型锚点：qualifier unwrap；指针接收者取 base 作查找
     通道（argv[0] 形态仍按原 receiver 判定，exec 同构）。 */
  clux_type_t *type = clux_type_unwrap(sema_get_node_type(m->sema, receiver));
  int by_ptr = 0;
  if (type && clux_type_get_kind(type) == CLUX_TYPE_PTR) {
    by_ptr = 1;
    type = clux_type_unwrap(clux_type_get_ptr_base(type));
  }
  if (!type || clux_type_get_kind(type) != CLUX_TYPE_STRUCT ||
      !clux_struct_is_method(type, mname)) {
    allocator_free(m->scratch, (void **)&mname);
    return; /* func 值字段调用/非 struct 接收者：通用路径 */
  }
  const char *struct_name = clux_type_get_name(type);
  char *key = struct_name ? mnt_join_key(m, struct_name, mname) : NULL;
  if (!key) {
    allocator_free(m->scratch, (void **)&mname);
    m->failed = 1;
    return;
  }
  const char *id = sema_fixpoint_func_id(m->fp, key);
  allocator_free(m->scratch, (void **)&mname);
  if (!id) {
    m->failed = 1;
    return;
  }
  node_t *leaf =
      pa_ident_leaf(m->ctx, m->channel, id, node_get_location(method_ref));
  node_t *self_arg = receiver;
  if (leaf && !by_ptr) {
    /* 值接收者取址：后缀形态复用 binary（无右叶），符号 ".&"。 */
    node_t *addr = create_binary_node(m->channel);
    node_t *sym = mnt_symbol_leaf(m, ".&", node_get_location(receiver));
    if (addr && sym) {
      node_set_location(addr, node_get_location(receiver));
      binary_node_set_left(addr, receiver);
      binary_node_set_symbol(addr, sym);
      self_arg = addr;
    } else {
      if (addr) {
        delete_node(&addr);
      }
      if (sym) {
        delete_node(&sym);
      }
      leaf = NULL;
    }
  }
  if (!leaf) {
    m->failed = 1;
    return;
  }
  call_node_set_callee(node, leaf);
  vec_insert(node_get_children(node), CLUX_EXPR_CALL_FIRST_ARG, self_arg);
}

/* STMT_VAR TYPE 槽回填（移植 clone.c sema_clone_var_fixup 的守卫与
   分层语义，目标通道换 pass arena id 叶）。 */
static void mnt_var_fixup(mnt_env_t *m, node_t *stmt, node_t *value) {
  const location_t *loc = node_get_location(value);
  const char *type_name = NULL;
  char *owned_name = NULL;
  node_kind_t kind = node_get_kind(value);
  if (kind == CLUX_NODE_LITERAL_BOOLEAN) {
    type_name = "bool";
  } else if (kind == CLUX_NODE_LITERAL_NUMERIC) {
    char *text = location_get(loc, m->scratch);
    if (!text) {
      m->failed = 1;
      return;
    }
    size_t num_len = 0;
    const char *suffix = sema_render_strip_suffix(text, strlen(text), &num_len);
    if (suffix) {
      type_name = suffix;
    } else {
      /* 无后缀整数默认 i32：VALUE 文本补后缀（mount_arena——树上 loc
         offset 指向该文本，须跨 pass 存活；synthetic loc 原地改写，
         不替换节点）。 */
      char suffixed[64];
      if (snprintf(suffixed, sizeof(suffixed), "%si32", text) <
          (int)sizeof(suffixed)) {
        size_t len = strlen(suffixed);
        char *owned =
            m->ctx->sema && m->ctx->sema->mount_arena
                ? (char *)pass_arena_alloc(m->ctx->sema->mount_arena, len + 1)
                : mnt_text(m, suffixed, len);
        if (owned && m->ctx->sema && m->ctx->sema->mount_arena) {
          memcpy(owned, suffixed, len + 1);
        }
        if (owned) {
          location_t relocated = *loc;
          relocated.begin.offset = owned;
          relocated.end.offset = owned + len;
          location_mark_synthetic(&relocated);
          node_set_location(value, &relocated);
          type_name = "i32";
        } else {
          m->failed = 1;
        }
      }
    }
    allocator_free(m->scratch, (void **)&text);
  } else if (kind == CLUX_NODE_EXPR_CONSTRUCT) {
    node_t *value_type = construct_node_get_type(value);
    if (value_type) {
      owned_name = mnt_leaf_text(m, value_type);
      if (owned_name) {
        type_name = owned_name;
      }
    }
  }
  /* 第一层（字面量/构造）不覆盖：兜底查类型结果表（§8.5）。具名类型
     原名即 id 顺带登记进不动点表；func 类型/无名类型不强填（§2.8
     边界，回填面与旧管线一致）。 */
  if (!type_name) {
    clux_type_t *type = sema_get_node_type(m->sema, stmt);
    if (type && clux_type_get_kind(type) != CLUX_TYPE_FUNC) {
      const char *name = clux_type_get_name(type);
      if (name && name[0]) {
        type_name = name;
        if (!sema_fixpoint_type_id(m->fp, type)) {
          m->failed = 1;
        }
      }
    }
  }
  if (type_name && !m->failed) {
    node_t *leaf = pa_ident_leaf(m->ctx, m->channel, type_name, loc);
    if (!leaf) {
      m->failed = 1;
    } else {
      node_set_child(stmt, CLUX_STMT_VAR_TYPE, leaf);
    }
  }
  allocator_free(m->scratch, (void **)&owned_name);
}

static int mnt_visit_var(mnt_env_t *m, node_t *node) {
  /* 变量名登记为遮蔽绑定（callee 解析时同名函数被遮蔽）。 */
  node_t *name = stmt_var_node_get_name(node);
  if (name && mnt_is_name_form(name)) {
    char *text = mnt_leaf_text(m, name);
    if (!text) {
      return -1;
    }
    int plain = strchr(text, '$') == NULL;
    if (plain && mnt_register(m, text, NULL) != 0) {
      allocator_free(m->scratch, (void **)&text);
      return -1;
    }
    allocator_free(m->scratch, (void **)&text);
  }
  vec_t *children = node_get_children(node);
  if (vec_get_size(children) < (size_t)CLUX_STMT_VAR_FIRST_DECORATOR) {
    return mnt_visit_children(m, node);
  }
  node_t *type_child = (node_t *)vec_get(children, CLUX_STMT_VAR_TYPE);
  node_t *value_child = (node_t *)vec_get(children, CLUX_STMT_VAR_VALUE);
  if (!type_child && value_child) {
    mnt_var_fixup(m, node, value_child);
    if (m->failed) {
      return -1;
    }
  }
  return mnt_visit_children(m, node);
}

static int mnt_visit_func(mnt_env_t *m, node_t *node) {
  node_t *decl = stmt_func_node_get_func_decl(node);
  if (!decl) {
    return mnt_visit_children(m, node);
  }
  node_t *name = func_decl_node_get_name(decl);
  node_t *body = func_decl_node_get_body(decl);
  /* 无体=前向声明壳（未 seal）：不挂载不注册，名字与引用点保持原文
     （输出期展示名与原名一致，树文本自洽）。合成名（$）跳过。 */
  if (!name || !body || !mnt_is_plain_name(m, name)) {
    return mnt_visit_children(m, node);
  }
  char *text = mnt_leaf_text(m, name);
  if (!text) {
    return -1;
  }
  mnt_frame_t *frame = mnt_top_frame(m);
  char *key = mnt_join_key(m, frame ? frame->prefix : "", text);
  allocator_free(m->scratch, (void **)&text);
  if (!key) {
    return -1;
  }
  const char *id = sema_fixpoint_func_id(m->fp, key);
  if (!id) {
    return -1;
  }
  node_t *leaf = pa_ident_leaf(m->ctx, m->channel, id, node_get_location(name));
  if (!leaf) {
    return -1;
  }
  func_decl_node_set_name(decl, leaf);
  /* 定义名在所属作用域可见（源码序）；体帧另注册供递归解析。 */
  text = mnt_leaf_text(m, name);
  if (!text) {
    return -1;
  }
  int rc = mnt_register(m, text, id);
  allocator_free(m->scratch, (void **)&text);
  if (rc != 0) {
    return -1;
  }
  /* 体帧前缀 = key：声明头（捕获/形参/返回类型）随体帧遍历（类型
     表达式不改写），嵌套函数键由此逐层累积。 */
  if (mnt_push_frame(m, key) != 0) {
    return -1;
  }
  /* 捕获名/形参名登记为体帧遮蔽绑定——同名函数被内层形参/捕获遮蔽时
     callee 不改写（N2 条目/捕获文本匹配正确性的前置）。仅用户源码名。 */
  node_t *captures = func_decl_node_get_captures(decl);
  for (size_t idx = 0;
       captures && idx < func_captures_node_get_capture_count(captures);
       idx++) {
    node_t *cap = func_captures_node_get_capture(captures, idx);
    node_t *cap_name = cap ? func_capture_node_get_name(cap) : NULL;
    if (cap_name && mnt_is_name_form(cap_name)) {
      text = mnt_leaf_text(m, cap_name);
      if (!text) {
        mnt_pop_frame(m);
        return -1;
      }
      int plain = strchr(text, '$') == NULL;
      if (plain && mnt_register(m, text, NULL) != 0) {
        allocator_free(m->scratch, (void **)&text);
        mnt_pop_frame(m);
        return -1;
      }
      allocator_free(m->scratch, (void **)&text);
    }
  }
  node_t *params = func_decl_node_get_params(decl);
  for (size_t idx = 0; params && idx < func_params_node_get_param_count(params);
       idx++) {
    node_t *param = func_params_node_get_param(params, idx);
    node_t *param_name = param ? func_param_node_get_name(param) : NULL;
    if (param_name && mnt_is_name_form(param_name)) {
      text = mnt_leaf_text(m, param_name);
      if (!text) {
        mnt_pop_frame(m);
        return -1;
      }
      int plain = strchr(text, '$') == NULL;
      if (plain && mnt_register(m, text, NULL) != 0) {
        allocator_free(m->scratch, (void **)&text);
        mnt_pop_frame(m);
        return -1;
      }
      allocator_free(m->scratch, (void **)&text);
    }
  }
  rc = mnt_visit_children(m, node);
  mnt_pop_frame(m);
  return rc;
}

static int mnt_visit(mnt_env_t *m, node_t *node) {
  if (!node) {
    return 0;
  }
  switch (node_get_kind(node)) {
  case CLUX_NODE_STMT_FUNC:
    return mnt_visit_func(m, node);
  case CLUX_NODE_STMT_VAR:
    return mnt_visit_var(m, node);
  case CLUX_NODE_EXPR_CALL:
    mnt_fix_member_call(m, node);
    if (m->failed) {
      return -1;
    }
    mnt_rewrite_callee(m, node);
    if (m->failed) {
      return -1;
    }
    return mnt_visit_children(m, node);
  case CLUX_NODE_STMT_STRUCT: {
    /* struct 帧（T9）：prefix=struct 名 → 方法键 "S.m" 带类型限定，
       跨类型同名方法不撞 id；方法体帧随之嵌套 "S.m.<inner>"。无名/
       非名字形态（不可能出现在合法声明，防御）退化为不 push，行为
       与旧键形态一致。 */
    node_t *decl = stmt_struct_node_get_struct_decl(node);
    node_t *name = decl ? struct_decl_node_get_name(decl) : NULL;
    if (!name || !mnt_is_name_form(name)) {
      return mnt_visit_children(m, node);
    }
    char *text = mnt_leaf_text(m, name);
    if (!text) {
      return -1;
    }
    int rc = mnt_push_frame(m, text);
    allocator_free(m->scratch, (void **)&text);
    if (rc != 0) {
      return -1;
    }
    rc = mnt_visit_children(m, node);
    mnt_pop_frame(m);
    return rc;
  }
  case CLUX_NODE_STMT_BLOCK: {
    /* 块帧：序号入键路径，同级兄弟块同名函数天然消歧。"#" 不出现在
       标识符中——块前缀与函数名的键空间隔离（模块级块 "#b3" ≠ 函数
       "b3" 键 "b3"，嵌套键不双源撞键）。上限同 join_key 512。 */
    mnt_frame_t *parent = mnt_top_frame(m);
    const char *parent_prefix = parent && parent->prefix ? parent->prefix : "";
    char prefix[512];
    int wrote = snprintf(
        prefix, sizeof(prefix), "%s#b%zu", parent_prefix, ++m->scope_seq);
    if (wrote < 0 || (size_t)wrote >= sizeof(prefix)) {
      return -1; /* 前缀超限：防截断撞键 */
    }
    if (mnt_push_frame(m, prefix) != 0) {
      return -1;
    }
    int rc = mnt_visit_children(m, node);
    mnt_pop_frame(m);
    return rc;
  }
  default:
    return mnt_visit_children(m, node);
  }
}

int phase_a_mount_ids(pass_ctx_t *ctx, node_t *tree) {
  if (!ctx || !tree) {
    return -1;
  }
  allocator_t *facade = pass_arena_facade(ctx->arena);
  if (!facade) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return -1;
  }
  mnt_env_t env;
  env.ctx = ctx;
  env.sema = ctx->sema;
  env.fp = &ctx->sema->fixpoint;
  env.channel = facade;
  env.scratch = clux_context_get_allocator(ctx->engine);
  env.scope_seq = 0;
  env.failed = 0;
  env.frames = create_vec(facade);
  if (!env.frames || mnt_push_frame(&env, "") != 0) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return -1;
  }
  int rc = mnt_visit(&env, tree);
  mnt_pop_frame(&env);
  if (rc != 0 || env.failed) {
    clux_context_diag(
        ctx->engine, CLUX_DIAG_ERROR, NULL, "pipeline out of memory");
    return -1;
  }
  return 0;
}
