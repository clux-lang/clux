/* __deref__/__const_deref__ 魔法方法链（白皮书 §3.15/§3.15.5）。
   派发在 exec 层：钩子是真函数，调用须跨 clux 函数帧（invoke 帧协议
   在 exec），engine 不能反向调 exec。AST 保持 a.x 原样（运行期回退，
   无 sema 改写），check 影子层在 check1.c 静态同构。
   链协议：从接收者出发逐层推进视图——指针经引擎 deref 一步（const
   随 pointee 保留）；struct 视图先查直接成员（字段/方法名单，命中即
   返回），未命中按 const 矩阵选钩子：
   - 非 const 接收者：优先 __deref__，缺省降级 __const_deref__
     （safe_cast *T → *const T 加 const 吸收，安全方向）；
   - const 接收者：仅认 __const_deref__，仅有 __deref__ 时报 error
     （丢 const 会撕毁写保护）。
   环或超深由深度护栏拦截（默认 8，CLUX_MAGIC_DEREF_DEPTH 覆盖，
   0 禁用整条展开）。 */
#include "exec/magic.h"
#include "engine/context.h"
#include "engine/func.h"
#include "engine/error.h"
#include "engine/ptr.h"
#include "engine/qualifier.h"
#include "engine/struct.h"
#include "engine/type.h"
#include "engine/value.h"
#include "exec/call.h"
#include <stdbool.h>
#include <stddef.h>

#define MAGIC_DEREF "__deref__"
#define MAGIC_CONST_DEREF "__const_deref__"
#define MAGIC_INDEX "__index__"
#define MAGIC_CONST_INDEX "__const_index__"
#define MAGIC_SLICE "__slice__"
#define MAGIC_CONST_SLICE "__const_slice__"
#define MAGIC_LEN "__len__"
#define MAGIC_ASSIGN "__assign__"
#define MAGIC_CALL "__call__"

typedef bool (*magic_accept_fn)(clux_type_t *unwrapped, const char *name);

static bool magic_accept_field(clux_type_t *type, const char *name) {
  return clux_struct_find_field(type, name) != NULL;
}

static bool magic_accept_method(clux_type_t *type, const char *name) {
  return clux_struct_is_method(type, name);
}

static clux_type_t *magic_unwrap(clux_value_t *value) {
  clux_type_t *type = clux_value_get_type(value);
  clux_type_t *unwrapped = clux_type_unwrap(type);
  return unwrapped ? unwrapped : type;
}

/* const 矩阵选钩子（prefer/fallback 构成钩子名对）：返回选中钩子名；
   链断返回 NULL 并按需产出硬错误（const 接收者仅有非 const 钩子——
   丢 const 拒绝）。 */
static clux_value_t *magic_select_hook(clux_context_t *ctx,
                                       clux_value_t *current,
                                       clux_type_t *unwrapped,
                                       const char *prefer,
                                       const char *fallback,
                                       const location_t *loc,
                                       const char **hook) {
  bool is_const = clux_type_is_const(clux_value_get_type(current));
  bool has_prefer = clux_struct_is_method(unwrapped, prefer);
  bool has_fallback = clux_struct_is_method(unwrapped, fallback);
  if (is_const) {
    if (has_fallback) {
      *hook = fallback;
      return NULL;
    }
    if (has_prefer) {
      /* C++ const 原则单向门：const 接收者不可经非 const 钩子丢 const。 */
      const char *type_name = clux_type_get_name(unwrapped);
      return clux_context_create_error_message(
          ctx,
          loc,
          "cannot drop 'const' to call '%s' on type '%s'",
          prefer,
          type_name ? type_name : "<unknown>");
    }
    return NULL; /* 双钩子皆缺：链断 */
  }
  if (has_prefer) {
    *hook = prefer;
    return NULL;
  }
  if (has_fallback) {
    /* 非 const 接收者降级：加 const 安全，safe_cast 吸收。 */
    *hook = fallback;
    return NULL;
  }
  return NULL; /* 链断 */
}

/* 钩子调用一步：receiver 前置为一般首参（值接收者取址，指针原样），
   self 形参经 safe_cast 吸收（与 exec_member_call 同款 C++ const
   原则通道），extra 为追加实参（如 __index__ 的 i，按值传入），
   invoke 帧协议执行。返回链上下一视图。 */
static clux_value_t *magic_invoke_hook(clux_context_t *ctx,
                                       clux_value_t *current,
                                       const char *hook,
                                       clux_value_t **extra,
                                       size_t extra_count,
                                       const location_t *loc) {
  clux_type_t *unwrapped = magic_unwrap(current);
  if (clux_type_get_kind(unwrapped) == CLUX_TYPE_PTR) {
    /* 指针形态接收者（如 __call__ 的 *T callee）：钩子在 base struct
       的方法表上，剥一层指针再查（接收者值本身仍原样作 self）。 */
    clux_type_t *base = clux_type_get_ptr_base(unwrapped);
    unwrapped = base ? clux_type_unwrap(base) : NULL;
  }
  if (!unwrapped) {
    return NULL;
  }
  clux_value_t *method = clux_context_struct_attr(ctx, unwrapped, hook, loc);
  if (!method || clux_value_is_error(method)) {
    return method;
  }
  clux_value_t *argv[extra_count + 1];
  clux_value_t *first = current;
  if (clux_type_get_kind(clux_value_get_type(current)) != CLUX_TYPE_PTR) {
    first = clux_context_ref(ctx, current, loc);
    if (!first || clux_value_is_error(first)) {
      return first;
    }
  }
  clux_type_t *self_param = clux_func_get_param(clux_value_get_type(method), 0);
  if (self_param && !clux_type_equal(clux_value_get_type(first), self_param)) {
    clux_value_t *absorbed =
        clux_context_safe_cast(ctx, first, self_param, loc);
    if (!absorbed || clux_value_is_error(absorbed)) {
      return absorbed;
    }
    first = absorbed;
  }
  argv[0] = first;
  for (size_t idx = 0; idx < extra_count; idx++) {
    /* extra 实参与 self 同款走 safe_cast 吸收（恒等直过、安全方向
       吸收、不安全拒绝），与 check 影子层的 check_safe_cast_gap 对齐，
       消除"check 放行而 exec 拒绝"的缝隙。 */
    clux_value_t *arg = extra[idx];
    clux_type_t *param =
        clux_func_get_param(clux_value_get_type(method), idx + 1);
    if (arg && param && !clux_type_equal(clux_value_get_type(arg), param)) {
      clux_value_t *absorbed = clux_context_safe_cast(ctx, arg, param, loc);
      if (!absorbed || clux_value_is_error(absorbed)) {
        return absorbed;
      }
      arg = absorbed;
    }
    argv[idx + 1] = arg;
  }
  exec_call_install_executor(ctx);
  return clux_context_invoke(ctx, method, extra_count + 1, argv, loc);
}

/* 链驱动（成员查找型）：视图上 accept 命中即返回该视图；指针自动
   deref 一步（不消耗钩子深度）；struct 未命中按矩阵走钩子。NULL =
   链断（调用方保留原错误）；error 值 = 链上硬错误。 */
static clux_value_t *magic_walk(clux_context_t *ctx,
                                clux_value_t *receiver,
                                magic_accept_fn accept,
                                const char *name,
                                const location_t *loc) {
  size_t limit = clux_context_get_magic_deref_depth(ctx);
  if (limit == 0) {
    return NULL; /* 禁用整条展开：链断 */
  }
  size_t depth = 0;
  clux_value_t *current = receiver;
  for (;;) {
    clux_type_t *unwrapped = magic_unwrap(current);
    clux_type_kind_t kind = clux_type_get_kind(unwrapped);
    if (kind == CLUX_TYPE_PTR) {
      current = clux_context_deref(ctx, current, loc);
      if (!current || clux_value_is_error(current)) {
        return current;
      }
      continue;
    }
    if (kind != CLUX_TYPE_STRUCT) {
      return NULL; /* 不可解析形态：链断 */
    }
    if (accept(unwrapped, name)) {
      return current;
    }
    if (depth >= limit) {
      return clux_context_create_error_message(
          ctx,
          loc,
          "deref chain of '%s' exceeds depth limit %zu",
          MAGIC_DEREF,
          limit);
    }
    depth++;
    const char *hook = NULL;
    clux_value_t *denied = magic_select_hook(
        ctx, current, unwrapped, MAGIC_DEREF, MAGIC_CONST_DEREF, loc, &hook);
    if (denied) {
      return denied;
    }
    if (!hook) {
      return NULL; /* 链断 */
    }
    current = magic_invoke_hook(ctx, current, hook, NULL, 0, loc);
    if (!current || clux_value_is_error(current)) {
      return current;
    }
  }
}

clux_value_t *exec_magic_member_view(clux_context_t *ctx,
                                     clux_value_t *receiver,
                                     const char *name,
                                     const location_t *loc) {
  return magic_walk(ctx, receiver, magic_accept_field, name, loc);
}

clux_value_t *exec_magic_method_view(clux_context_t *ctx,
                                     clux_value_t *receiver,
                                     const char *name,
                                     const location_t *loc) {
  return magic_walk(ctx, receiver, magic_accept_method, name, loc);
}

clux_value_t *exec_magic_deref_once(clux_context_t *ctx,
                                    clux_value_t *operand,
                                    const location_t *loc) {
  if (!operand || clux_value_is_error(operand)) {
    return NULL;
  }
  clux_type_t *unwrapped = magic_unwrap(operand);
  if (clux_type_get_kind(unwrapped) != CLUX_TYPE_STRUCT) {
    return NULL; /* 指针走引擎 deref 原通道，其余形态不归此处 */
  }
  if (clux_context_get_magic_deref_depth(ctx) == 0) {
    return NULL; /* 禁用整条展开 */
  }
  const char *hook = NULL;
  clux_value_t *denied = magic_select_hook(
      ctx, operand, unwrapped, MAGIC_DEREF, MAGIC_CONST_DEREF, loc, &hook);
  if (denied) {
    return denied;
  }
  if (!hook) {
    return NULL;
  }
  clux_value_t *next = magic_invoke_hook(ctx, operand, hook, NULL, 0, loc);
  if (!next || clux_value_is_error(next)) {
    return next;
  }
  /* 钩子返回指针：补引擎 deref 产 base 视图（.* 的语义是产 base）。 */
  if (clux_type_kind_unwrap(clux_value_get_type(next)) == CLUX_TYPE_PTR) {
    return clux_context_deref(ctx, next, loc);
  }
  return next;
}

/* `a[i]` 下标回退（白皮书 §3.15.4）：a[i] 等价
   (#typeof(a)::__index__(a.&, i)).*——const 矩阵与 __deref__ 成对同款，
   i 按值作第二实参；钩子返回指针 R 再补引擎 deref 产元素视图（读写
   都作用于该视图，写穿由通用 assign 完成）。index 是一次性派发
   （无链式推进），不消耗 deref 深度；R 为带 __deref__ 的 struct 时
   走 deref_once（其护栏自然生效）。 */
clux_value_t *exec_magic_index_view(clux_context_t *ctx,
                                    clux_value_t *receiver,
                                    clux_value_t *index,
                                    const location_t *loc) {
  if (!receiver || clux_value_is_error(receiver) || !index ||
      clux_value_is_error(index)) {
    return NULL;
  }
  clux_type_t *unwrapped = magic_unwrap(receiver);
  if (clux_type_get_kind(unwrapped) != CLUX_TYPE_STRUCT) {
    return NULL; /* 内建下标形态不归此处（引擎 index 原通道优先） */
  }
  const char *hook = NULL;
  clux_value_t *denied = magic_select_hook(
      ctx, receiver, unwrapped, MAGIC_INDEX, MAGIC_CONST_INDEX, loc, &hook);
  if (denied) {
    return denied;
  }
  if (!hook) {
    return NULL; /* 链断：调用方保留原下标错误 */
  }
  clux_value_t *next = magic_invoke_hook(ctx, receiver, hook, &index, 1, loc);
  if (!next || clux_value_is_error(next)) {
    return next;
  }
  /* R 必须可解引用（§3.15.2 表）：指针补 deref 产元素视图；带
     __deref__ 的 struct 走 deref_once；其余形态链断（原错误保留）。 */
  clux_type_t *next_unwrapped = magic_unwrap(next);
  if (clux_type_get_kind(next_unwrapped) == CLUX_TYPE_PTR) {
    return clux_context_deref(ctx, next, loc);
  }
  if (clux_type_get_kind(next_unwrapped) == CLUX_TYPE_STRUCT) {
    return exec_magic_deref_once(ctx, next, loc);
  }
  return NULL;
}

/* `a[lo:hi]` 切片回退（白皮书 §3.15.4）：a[lo:hi] 等价
   #typeof(a)::__slice__(a.&, lo, hi)——const 矩阵与 __index__ 成对
   同款，lo/hi 按值作第二/三实参；缺省边界在此补全：lo 缺省补 0usize，
   hi 缺省调用 __len__（一次性派发，单钩子，self 加 const 安全吸收），
   无 __len__ 报错。结果不额外解引用（__slice__ 直接返回值，通常
   []T）。一次性派发，不消耗 deref 深度。 */
clux_value_t *exec_magic_slice_view(clux_context_t *ctx,
                                    clux_value_t *receiver,
                                    clux_value_t *lo,
                                    clux_value_t *hi,
                                    const location_t *loc) {
  if (!receiver || clux_value_is_error(receiver)) {
    return NULL;
  }
  clux_type_t *unwrapped = magic_unwrap(receiver);
  if (clux_type_get_kind(unwrapped) != CLUX_TYPE_STRUCT) {
    return NULL; /* 内建切片形态不归此处（引擎 slice 原通道优先） */
  }
  const char *hook = NULL;
  clux_value_t *denied = magic_select_hook(
      ctx, receiver, unwrapped, MAGIC_SLICE, MAGIC_CONST_SLICE, loc, &hook);
  if (denied) {
    return denied;
  }
  if (!hook) {
    return NULL; /* 链断：调用方保留原切片错误 */
  }
  clux_value_t *low = lo;
  if (!low) {
    low = clux_context_create_usize(ctx, 0, NULL, loc);
    if (!low || clux_value_is_error(low)) {
      return low;
    }
  }
  clux_value_t *high = hi;
  if (!high) {
    /* 省略上界 ⇒ #len(a)：__len__ 缺失按白皮书报错。 */
    if (!clux_struct_is_method(unwrapped, MAGIC_LEN)) {
      const char *type_name = clux_type_get_name(unwrapped);
      return clux_context_create_error_message(
          ctx,
          loc,
          "omitted upper bound requires '__len__' on type '%s'",
          type_name ? type_name : "<unknown>");
    }
    high = magic_invoke_hook(ctx, receiver, MAGIC_LEN, NULL, 0, loc);
    if (!high || clux_value_is_error(high)) {
      return high;
    }
  }
  clux_value_t *extra[2] = {low, high};
  return magic_invoke_hook(ctx, receiver, hook, extra, 2, loc);
}

/* ---- 运算符魔法（白皮书 §3.15.2）：op → 钩子名映射 ---- */

static const char *magic_binary_hook(clux_binary_op_t op) {
  switch (op) {
  case CLUX_OP_ADD:
    return "__add__";
  case CLUX_OP_SUB:
    return "__sub__";
  case CLUX_OP_MUL:
    return "__mul__";
  case CLUX_OP_DIV:
    return "__div__";
  case CLUX_OP_MOD:
    return "__mod__";
  case CLUX_OP_AND:
    return "__and__";
  case CLUX_OP_OR:
    return "__or__";
  case CLUX_OP_XOR:
    return "__xor__";
  case CLUX_OP_SHL:
    return "__shl__";
  case CLUX_OP_SHR:
    return "__shr__";
  case CLUX_OP_EQ:
  case CLUX_OP_NE:
    return "__eq__";
  case CLUX_OP_LT:
    return "__lt__";
  case CLUX_OP_LE:
    return "__le__";
  case CLUX_OP_GT:
    return "__gt__";
  case CLUX_OP_GE:
    return "__ge__";
  default:
    return NULL;
  }
}

static int magic_binary_is_compare(clux_binary_op_t op) {
  return op == CLUX_OP_EQ || op == CLUX_OP_NE || op == CLUX_OP_LT ||
         op == CLUX_OP_LE || op == CLUX_OP_GT || op == CLUX_OP_GE;
}

static const char *magic_prefix_hook(clux_prefix_op_t op) {
  switch (op) {
  case CLUX_OP_NEGATIVE:
    return "__neg__";
  case CLUX_OP_NOT:
    return "__bnot__";
  case CLUX_OP_LNOT:
    return "__not__";
  default:
    return NULL; /* 一元 '+' 无对应钩子，不派发 */
  }
}

/* 比较族/逻辑非钩子的 bool 返回强制：链上签名违规报硬错误（与 check-1
   check_magic_*_once 同文案）。 */
static clux_value_t *magic_require_bool(clux_context_t *ctx,
                                        clux_value_t *result,
                                        const char *hook,
                                        clux_type_t *unwrapped,
                                        const location_t *loc) {
  if (clux_type_get_kind(clux_value_get_type(result)) == CLUX_TYPE_BOOL) {
    return NULL;
  }
  const char *type_name = clux_type_get_name(unwrapped);
  return clux_context_create_error_message(
      ctx,
      loc,
      "magic method '%s' on type '%s' must return 'bool'",
      hook,
      type_name ? type_name : "<unknown>");
}

/* 二元运算符回退（白皮书 §3.15.1/§3.15.2）：引擎 binary 槽位失败且
   前导操作数为 struct 时单钩子派发——算术/位运算 10 个、比较 4 个、
   __eq__ 同时服务 == 与 !=（!= 对 bool 结果经引擎逻辑非槽位取反）。
   rhs 按指针传（b.&）：值形态经 clux_context_ref 取址（非左值时引用
   的是引擎值存储，语义等价物化临时副本），*R → *const R 由钩子调用的
   safe_cast 吸收；self 通道与既有魔法一致（值接收者取址）。比较族
   强制 bool 返回。一次性派发，不消耗 deref 深度。返回 NULL 表示链断
   （调用方保留原运算错误），error 值为硬错误优先传播。 */
clux_value_t *exec_magic_binary_view(clux_context_t *ctx,
                                     clux_value_t *left,
                                     clux_value_t *right,
                                     clux_binary_op_t op,
                                     const location_t *loc) {
  if (!left || clux_value_is_error(left) || !right ||
      clux_value_is_error(right)) {
    return NULL;
  }
  clux_type_t *unwrapped = magic_unwrap(left);
  if (clux_type_get_kind(unwrapped) != CLUX_TYPE_STRUCT) {
    return NULL; /* 内建运算语义永远优先，其余形态不归此处 */
  }
  const char *hook = magic_binary_hook(op);
  if (!hook || !clux_struct_is_method(unwrapped, hook)) {
    return NULL; /* 链断：调用方保留原运算错误 */
  }
  clux_value_t *rhs = right;
  if (clux_type_get_kind(clux_value_get_type(right)) != CLUX_TYPE_PTR) {
    rhs = clux_context_ref(ctx, right, loc);
    if (!rhs || clux_value_is_error(rhs)) {
      return rhs;
    }
  }
  clux_value_t *result = magic_invoke_hook(ctx, left, hook, &rhs, 1, loc);
  if (!result || clux_value_is_error(result)) {
    return result;
  }
  if (magic_binary_is_compare(op)) {
    clux_value_t *denied =
        magic_require_bool(ctx, result, hook, unwrapped, loc);
    if (denied) {
      return denied;
    }
    if (op == CLUX_OP_NE) {
      /* != 自动取反：__eq__ 的 bool 结果走引擎逻辑非槽位（内建语义）。 */
      result = clux_context_prefix(ctx, CLUX_OP_LNOT, result, loc);
    }
  }
  return result;
}

/* 前缀一元回退（§3.15.2）：-a → __neg__、~a → __bnot__、!a → __not__
   （强制 bool 返回）；一元 + 不派发。一次性派发，返回契约与二元回退
   一致（NULL 链断 / error 硬错误）。 */
clux_value_t *exec_magic_prefix_view(clux_context_t *ctx,
                                     clux_value_t *operand,
                                     clux_prefix_op_t op,
                                     const location_t *loc) {
  if (!operand || clux_value_is_error(operand)) {
    return NULL;
  }
  const char *hook = magic_prefix_hook(op);
  if (!hook) {
    return NULL; /* 一元 '+' 无钩子 */
  }
  clux_type_t *unwrapped = magic_unwrap(operand);
  if (clux_type_get_kind(unwrapped) != CLUX_TYPE_STRUCT) {
    return NULL;
  }
  if (!clux_struct_is_method(unwrapped, hook)) {
    return NULL; /* 链断：调用方保留原运算错误 */
  }
  clux_value_t *result = magic_invoke_hook(ctx, operand, hook, NULL, 0, loc);
  if (!result || clux_value_is_error(result)) {
    return result;
  }
  if (op == CLUX_OP_LNOT) {
    clux_value_t *denied =
        magic_require_bool(ctx, result, hook, unwrapped, loc);
    if (denied) {
      return denied;
    }
  }
  return result;
}

/* 赋值回退（白皮书 §3.15.2：a = b; → T::__assign__(a.&, b.&)）：
   target 为带 __assign__ 的 struct 且非 const 时派发一次，rhs 按指针
   传（值形态取址，*R → *const R 由钩子调用的 safe_cast 吸收）。钩子
   必须返回 void（非 void 报硬错误，与 check-1 同文案）。派发成功后
   跳过通用 assign 的 memcpy（赋值语义完全由钩子定义），但副作用对齐：
   清除 TDZ 标记、表达式产 target（与通用 assign 返回左值一致）。
   返回 NULL 表示链断（调用方走原 assign 通道：safe_cast + memcpy），
   error 值为硬错误优先传播，其余非 NULL 即成功产物 target。 */
clux_value_t *exec_magic_assign_view(clux_context_t *ctx,
                                     clux_value_t *target,
                                     clux_value_t *rhs,
                                     const location_t *loc) {
  if (!target || clux_value_is_error(target) || !rhs ||
      clux_value_is_error(rhs)) {
    return NULL;
  }
  clux_type_t *type = clux_value_get_type(target);
  if (clux_type_is_const(type)) {
    return NULL; /* const 目标走原通道报错，不在钩子层撕毁写保护 */
  }
  clux_type_t *unwrapped = magic_unwrap(target);
  if (clux_type_get_kind(unwrapped) != CLUX_TYPE_STRUCT) {
    return NULL; /* 只有 struct 归魔法派发 */
  }
  if (!clux_struct_is_method(unwrapped, MAGIC_ASSIGN)) {
    return NULL; /* 链断：调用方走原 assign 通道 */
  }
  clux_value_t *src = rhs;
  if (clux_type_get_kind(clux_value_get_type(rhs)) != CLUX_TYPE_PTR) {
    src = clux_context_ref(ctx, rhs, loc);
    if (!src || clux_value_is_error(src)) {
      return src;
    }
  }
  clux_value_t *result =
      magic_invoke_hook(ctx, target, MAGIC_ASSIGN, &src, 1, loc);
  if (!result) {
    /* 帧出口协议：裸 return; 的 void 产物就是 NULL——invoke 返回 NULL
       意味着钩子已成功跑完（失败一律产 error 值），不是链断。 */
    clux_value_set_tdz(target, false);
    return target;
  }
  if (clux_value_is_error(result)) {
    return result;
  }
  /* __assign__ 是 void 钩子：非 void 返回是签名违规（硬错误）。 */
  if (clux_type_get_kind(clux_value_get_type(result)) != CLUX_TYPE_VOID) {
    const char *type_name = clux_type_get_name(unwrapped);
    return clux_context_create_error_message(
        ctx,
        loc,
        "magic method '__assign__' on type '%s' must return 'void'",
        type_name ? type_name : "<unknown>");
  }
  /* 赋值语义已由钩子完成：清 TDZ 与通用 assign 对齐，表达式产 target。 */
  clux_value_set_tdz(target, false);
  return target;
}

/* 调用回退（白皮书 §3.15.2）：x(args) 在被调用者类型为带 __call__ 的
   struct 时派发 T::__call__(x.&, args...)——单钩子（无 const 对偶），
   const 语义由 self 形参 safe_cast 吸收通道自然保持（*const T 接收者对
   *T self 被协变方向拒绝）。实参按值作 extra 传入（与 __index__ 同款，
   各自经 safe_cast 吸收）。函数值/闭包/FUNC_TEMPLATE 路径不经过此处
   （调用方按 callee 类型分流）。一次性派发，不消耗 deref 深度。
   *dispatched 区分"链断"与"钩子已执行但产 void（裸 NULL 产物）"：
   链断时 *dispatched 为 false（调用方走原调用通道），error 值与其余
   非 NULL 产物优先传播。 */
clux_value_t *exec_magic_call(clux_context_t *ctx,
                              clux_value_t *callee,
                              clux_value_t **argv,
                              size_t argc,
                              const location_t *loc,
                              bool *dispatched) {
  *dispatched = false;
  if (!callee || clux_value_is_error(callee)) {
    return NULL;
  }
  clux_type_t *unwrapped = magic_unwrap(callee);
  if (clux_type_get_kind(unwrapped) == CLUX_TYPE_PTR) {
    /* 指针形态 callee（*T 值带 __call__ 直接调用）：钩子检查在
       base struct 上做，派发时指针原样作 self。 */
    clux_type_t *base = clux_type_get_ptr_base(unwrapped);
    unwrapped = base ? clux_type_unwrap(base) : NULL;
  }
  if (!unwrapped || clux_type_get_kind(unwrapped) != CLUX_TYPE_STRUCT) {
    return NULL; /* 函数值/闭包等可调用形态不归魔法派发 */
  }
  if (!clux_struct_is_method(unwrapped, MAGIC_CALL)) {
    return NULL; /* 链断：调用方走原调用通道 */
  }
  *dispatched = true;
  return magic_invoke_hook(ctx, callee, MAGIC_CALL, argv, argc, loc);
}

/* #len(a) 魔法派发（白皮书 §3.15.2）：operand 类型 qualifier unwrap 后
   （含指针 base 剥层，与批D __call__ 同款）为带 __len__ 的 struct 时派发
   T::__len__(a.&)——self 形参 *const T 由 safe_cast 吸收通道兼容。
   slice/array/str 的内建语义不经过此处（#len 内建入口内建优先）。
   *dispatched 为 false 表示链断（调用方走内建原生通道或报错），为 true
   时返回值即派发产物（error 值优先传播）。 */
clux_value_t *exec_magic_len(clux_context_t *ctx,
                             clux_value_t *operand,
                             const location_t *loc,
                             bool *dispatched) {
  *dispatched = false;
  if (!operand || clux_value_is_error(operand)) {
    return NULL;
  }
  clux_type_t *unwrapped = magic_unwrap(operand);
  if (clux_type_get_kind(unwrapped) == CLUX_TYPE_PTR) {
    /* 指针形态 operand（*T 值取长）：钩子检查在 base struct 上做，
       派发时指针原样作 self。 */
    clux_type_t *base = clux_type_get_ptr_base(unwrapped);
    unwrapped = base ? clux_type_unwrap(base) : NULL;
  }
  if (!unwrapped || clux_type_get_kind(unwrapped) != CLUX_TYPE_STRUCT) {
    return NULL;
  }
  if (!clux_struct_is_method(unwrapped, MAGIC_LEN)) {
    return NULL; /* 链断：调用方走内建错误通道 */
  }
  *dispatched = true;
  return magic_invoke_hook(ctx, operand, MAGIC_LEN, NULL, 0, loc);
}
