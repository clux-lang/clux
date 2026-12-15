#include "engine/type.h"
#include "core/allocator.h"
#include "core/rbtree.h"
#include "core/vec.h"
#include "engine/array.h"
#include "engine/class.h"
#include "engine/cunion.h"
#include "engine/interface.h"
#include "engine/optional.h"
#include "engine/qualifier.h"
#include "engine/struct.h"
#include "engine/tuple.h"
#include "engine/union.h"
#include <stdio.h>
#include <stdlib.h>
#include <stddef.h>
#include <string.h>
struct _clux_type_t {
  allocator_t *allocator;
  clux_type_kind_t kind;
  const char *name;
  size_t size;
  size_t align;
  bool seal;
  bool is_out; /* out 限定符正交字段（US202612150001 M1-1）：仅 PTR 对象
                  置位，*out T 与共享 base 的 *T 同桶双 interned */
  clux_type_trivial_t trivial; /* seal 时急切推导固化，前值 UNKNOWN */
  clux_vtable_t *vtable;
  void *meta;
  rbtree_t *children; /* key 为 kind，value 为拥有 child 的桶 vec_t */
};
clux_type_t *create_clux_type(allocator_t *allocator,
                              clux_type_kind_t kind,
                              const char *name,
                              size_t size,
                              size_t align,
                              clux_vtable_t *vtable) {
  clux_type_t *type = allocator_alloc(allocator, sizeof(struct _clux_type_t));
  type->allocator = allocator;
  type->kind = kind;
  size_t name_len = strlen(name) + 1;
  char *name_copy = allocator_alloc(allocator, name_len);
  (void)memcpy(name_copy, name, name_len);
  type->name = name_copy;
  type->size = size;
  type->align = align;
  type->vtable = vtable;
  type->meta = NULL;
  type->children = create_rbtree(allocator);
  type->seal = false;
  type->is_out = false;
  type->trivial = CLUX_TYPE_TRIVIAL_UNKNOWN;
  return type;
}
static void
delete_child_bucket(uintptr_t kind, vec_t *bucket, void *user_data) {
  (void)kind;
  (void)user_data;
  for (size_t idx = 0; idx < vec_get_size(bucket); idx++) {
    clux_type_t *child = vec_get(bucket, idx);
    delete_clux_type(&child);
  }
  delete_vec(&bucket);
}
void delete_clux_type(clux_type_t **self) {
  if (!self || !*self) {
    return;
  }
  clux_type_t *type = *self;
  rbtree_foreach(type->children, (rbtree_callback_t)delete_child_bucket, NULL);
  delete_rbtree(&type->children);
  /* meta 自有资源先经 vtable 析构（无槽位即连体单块布局），本体统一释放 */
  clux_vtable_t *vt = clux_type_get_vtable(type);
  if (vt && vt->delete_meta) {
    vt->delete_meta(type);
  }
  allocator_free(type->allocator, &type->meta);
  allocator_free(type->allocator, (void **)&type->name);
  allocator_free(type->allocator, (void **)self);
}
clux_type_kind_t clux_type_get_kind(clux_type_t *self) { return self->kind; }
size_t clux_type_get_size(clux_type_t *self) { return self->size; }
size_t clux_type_get_align(clux_type_t *self) { return self->align; }
const char *clux_type_get_name(clux_type_t *self) { return self->name; }
clux_vtable_t *clux_type_get_vtable(clux_type_t *self) { return self->vtable; }
allocator_t *clux_type_get_allocator(clux_type_t *self) {
  return self->allocator;
}
void *clux_type_create_meta(clux_type_t *self, size_t meta_size) {
  if (self->meta) {
    allocator_free(self->allocator, &self->meta);
  }
  self->meta = allocator_alloc(self->allocator, meta_size);
  return self->meta;
}
void *clux_type_get_meta(clux_type_t *self) { return self->meta; }
/* ---- 判等/协变的 coinduction 环检测（递归类型图） ----
   复合判等沿类型图递归展开（struct 字段/attr 值/subtype、func 签名、
   ptr base），递归类型——链表节点字段 *self、方法签名首参指回自身——
   在两个同构但不同实例的类型间比较时构成环，纯归纳比较会无限展开直至
   栈溢出。按 bisimulation 惯例处理：比较路径上再遇同一对视为"假设
   相等"直接放行——类型图有限且最小反例必然在有限展开内出现（内层
   return false 会沿路径传播），假设不会把不等判成相等。equal 对称，
   回边双向匹配；extends 方向敏感，仅同向匹配。比较是单线程纯函数，
   引擎不在此处可达 context，用文件内静态栈；超容量时不登记（退化为
   无环假设继续比较，仅理论上的超深路径受影响）。 */
typedef enum {
  TYPE_PAIR_EQUAL,
  TYPE_PAIR_EXTENDS,
} type_pair_kind_t;

typedef struct {
  type_pair_kind_t kind;
  clux_type_t *left;
  clux_type_t *right;
} type_pair_t;

#define TYPE_PAIR_STACK_CAP 256

static type_pair_t g_type_pair_stack[TYPE_PAIR_STACK_CAP];
static size_t g_type_pair_depth = 0;

static bool type_pair_assumed(type_pair_kind_t kind,
                              clux_type_t *left,
                              clux_type_t *right) {
  for (size_t idx = 0; idx < g_type_pair_depth; idx++) {
    const type_pair_t *pair = &g_type_pair_stack[idx];
    if (pair->kind != kind) {
      continue;
    }
    if (kind == TYPE_PAIR_EQUAL) {
      if ((pair->left == left && pair->right == right) ||
          (pair->left == right && pair->right == left)) {
        return true;
      }
    } else if (pair->left == left && pair->right == right) {
      return true;
    }
  }
  return false;
}

static bool
type_pair_push(type_pair_kind_t kind, clux_type_t *left, clux_type_t *right) {
  if (g_type_pair_depth >= TYPE_PAIR_STACK_CAP) {
    return false; /* 超容量：不登记，退化为无环比较 */
  }
  type_pair_t *pair = &g_type_pair_stack[g_type_pair_depth++];
  pair->kind = kind;
  pair->left = left;
  pair->right = right;
  return true;
}

bool clux_type_equal(clux_type_t *self, clux_type_t *other) {
  if (!self || !other) {
    return false;
  }
  if (self == other) {
    return true;
  }
  /* out 限定符判等严格参与比较（*out T ≠ *T），US202612150001 M1-1 */
  if (self->is_out != other->is_out) {
    return false;
  }
  if (type_pair_assumed(TYPE_PAIR_EQUAL, self, other)) {
    return true; /* 回边：比较路径上的祖先对，bisimulation 假设相等 */
  }
  bool pushed = type_pair_push(TYPE_PAIR_EQUAL, self, other);
  clux_vtable_t *vt = clux_type_get_vtable(self);
  bool result = vt && vt->type_equal && vt->type_equal(self, other);
  if (pushed) {
    g_type_pair_depth--;
  }
  return result;
}
bool clux_type_extends(clux_type_t *self, clux_type_t *base) {
  if (!self || !base) {
    return false;
  }
  if (self == base) {
    return true;
  }
  if (type_pair_assumed(TYPE_PAIR_EXTENDS, self, base)) {
    return true; /* 回边：同向祖先对（*A extends *B ⟺ A extends B） */
  }
  bool pushed = type_pair_push(TYPE_PAIR_EXTENDS, self, base);
  clux_vtable_t *vt = clux_type_get_vtable(self);
  bool result = vt && vt->type_extends && vt->type_extends(self, base);
  if (pushed) {
    g_type_pair_depth--;
  }
  return result;
}
clux_type_t *clux_type_find_child(clux_type_t *self,
                                  clux_type_kind_t kind,
                                  clux_type_child_pred_t pred,
                                  void *user_data) {
  vec_t *bucket = rbtree_find(self->children, (uintptr_t)kind);
  if (!bucket) {
    return NULL;
  }
  for (size_t idx = 0; idx < vec_get_size(bucket); idx++) {
    clux_type_t *child = vec_get(bucket, idx);
    if (!pred || pred(child, user_data)) {
      return child;
    }
  }
  return NULL;
}
void clux_type_add_child(clux_type_t *self,
                         clux_type_kind_t kind,
                         clux_type_t *child) {
  vec_t *bucket = rbtree_find(self->children, (uintptr_t)kind);
  if (!bucket) {
    bucket = create_vec(self->allocator);
    (void)rbtree_insert(self->children, (uintptr_t)kind, bucket);
  }
  (void)vec_push(bucket, child);
}

bool clux_type_set_size(clux_type_t *self, size_t size) {
  if (self->seal) {
    return false;
  }
  self->size = size;
  return true;
}
bool clux_type_set_align(clux_type_t *self, size_t align) {
  if (self->seal) {
    return false;
  }
  self->align = align;
  return true;
}
/* ---- 平凡性急切推导（delta-design §2.2）----
   seal 即布局定局，随即按 kind 递归推导并固化 trivial 字段。值形态
   成员在父类型构造前必已 seal（构造需子类型完整实例），推导点读成员
   的已固化平凡性，天然无环：递归值形态互引用在构造点即无法完成
   （布局/size 需子类型先定局），自引用只能经 *A——指针平凡。重复
   seal 幂等重推导，结果不变。 */
static clux_type_trivial_t member_trivial(clux_type_t *member) {
  return clux_type_is_trivial(member) ? CLUX_TYPE_TRIVIAL
                                      : CLUX_TYPE_NON_TRIVIAL;
}
static clux_type_trivial_t derive_trivial(clux_type_t *self) {
  switch (self->kind) {
  case CLUX_TYPE_CLASS:
    /* class 携带不变式与生命周期钩子，恒非平凡 */
    return CLUX_TYPE_NON_TRIVIAL;
  /* 指针/标量/str/slice/enum/bitfield/func/模板与引擎信号：平凡 */
  case CLUX_TYPE_PTR:
  case CLUX_TYPE_SLICE:
  case CLUX_TYPE_STR:
  case CLUX_TYPE_ENUM:
  case CLUX_TYPE_BITFIELD:
  case CLUX_TYPE_FUNC:
  case CLUX_TYPE_ERROR:
  case CLUX_TYPE_TYPE:
  case CLUX_TYPE_TYPE_TEMPLATE:
  case CLUX_TYPE_FUNC_TEMPLATE:
  case CLUX_TYPE_RETURN_SIGNAL:
  case CLUX_TYPE_BREAK_SIGNAL:
  case CLUX_TYPE_CONTINUE_SIGNAL:
    return CLUX_TYPE_TRIVIAL;
  /* 复合：按成员聚合（含 class 成员即非平凡） */
  case CLUX_TYPE_ARRAY:
    return member_trivial(clux_array_get_base(self));
  case CLUX_TYPE_OPTIONAL:
    return member_trivial(clux_type_get_optional_base(self));
  case CLUX_TYPE_CONST:
  case CLUX_TYPE_VOLATILE:
    return member_trivial(clux_type_get_qualified_base(self));
  case CLUX_TYPE_TUPLE:
    for (size_t idx = 0; idx < clux_tuple_elem_count(self); idx++) {
      if (!clux_type_is_trivial(clux_tuple_get_elem(self, idx))) {
        return CLUX_TYPE_NON_TRIVIAL;
      }
    }
    return CLUX_TYPE_TRIVIAL;
  case CLUX_TYPE_CUNION:
    for (size_t idx = 0; idx < clux_cunion_member_count(self); idx++) {
      if (!clux_type_is_trivial(clux_cunion_get_member(self, idx)->type)) {
        return CLUX_TYPE_NON_TRIVIAL;
      }
    }
    return CLUX_TYPE_TRIVIAL;
  case CLUX_TYPE_UNION:
    for (size_t idx = 0; idx < clux_union_member_count(self); idx++) {
      if (!clux_type_is_trivial(clux_union_get_member(self, idx)->type)) {
        return CLUX_TYPE_NON_TRIVIAL;
      }
    }
    return CLUX_TYPE_TRIVIAL;
  case CLUX_TYPE_STRUCT:
    for (size_t idx = 0; idx < clux_struct_field_count(self); idx++) {
      if (!clux_type_is_trivial(clux_struct_get_field(self, idx)->type)) {
        return CLUX_TYPE_NON_TRIVIAL;
      }
    }
    return CLUX_TYPE_TRIVIAL;
  /* 永不 seal 的类型（void/interface）不可达此分支：seal 即完整，
     而它们天然不完整；数值标量（I8..BOOL/ISIZE/USIZE）逐个列出
     而非 default 吸收，未列 kind 落 fail-fast。 */
  case CLUX_TYPE_I8:
  case CLUX_TYPE_I16:
  case CLUX_TYPE_I32:
  case CLUX_TYPE_I64:
  case CLUX_TYPE_U8:
  case CLUX_TYPE_U16:
  case CLUX_TYPE_U32:
  case CLUX_TYPE_U64:
  case CLUX_TYPE_F32:
  case CLUX_TYPE_F64:
  case CLUX_TYPE_BOOL:
  case CLUX_TYPE_ISIZE:
  case CLUX_TYPE_USIZE:
    return CLUX_TYPE_TRIVIAL;
  case CLUX_TYPE_VOID:
  case CLUX_TYPE_INTERFACE:
    break;
  }
  fprintf(stderr,
          "unreachable triviality derivation for type '%s' (kind %d)\n",
          self->name,
          (int)self->kind);
  abort();
}
/* 布局定局兜底：空聚合（无字段 struct/空元组/空 cunion 等）平铺结果
   size/align 为 0 时修正为 1，保证类型可寻址（C ABI 习惯）；void 是
   不完整类型永不 seal，天然不走此兜底，保持 size 0。 */
void clux_type_seal(clux_type_t *self) {
  if (self->size == 0) {
    self->size = 1;
  }
  if (self->align == 0) {
    self->align = 1;
  }
  self->seal = true;
  /* 布局定局即急切推导平凡性并固化（delta-design §2.2） */
  self->trivial = derive_trivial(self);
}
bool clux_type_is_seal(clux_type_t *self) { return self->seal; }
/* out 限定符正交字段访问器（US202612150001 M1-1）：is_out 置位仅发生在
   PTR 类型对象（*out T），由 ptr.c 的 out-ptr 构造器经 mark 通道置位。
   值位 `out T` 的类型层职责为零（值语义 x 就是 T），must-init 契约由
   parser 位置白名单（M1-2/M1-3）与 flowcheck 帧内 DFA（M2）承载。 */
bool clux_type_is_out_qualified(clux_type_t *self) {
  return self && self->is_out;
}
void clux_type_mark_out_qualified(clux_type_t *self) {
  self->is_out = true;
}
bool clux_type_is_trivial(clux_type_t *self) {
  /* void 永不 seal（不完整类型，#133 架构），但语义恒平凡：无对象、
     无析构，平凡性不依赖布局定局。签名位置（FFI 返回类型等，#424）
     消费此判定，须绕过 seal 前置契约直接短路。 */
  if (self->kind == CLUX_TYPE_VOID) {
    return true;
  }
  if (self->trivial == CLUX_TYPE_TRIVIAL_UNKNOWN) {
    fprintf(stderr,
            "type '%s' is not sealed: triviality is undecidable before the "
            "layout is final\n",
            self->name);
    abort();
  }
  return self->trivial == CLUX_TYPE_TRIVIAL;
}
