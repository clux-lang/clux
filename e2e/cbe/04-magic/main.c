#include "src/main.h"
#include "runtime/cluxrt.h"
typedef struct fc0ecd69_Num fc0ecd69_Num;
typedef struct fc0ecd69_Buf fc0ecd69_Buf;
typedef struct fc0ecd69_Inner fc0ecd69_Inner;
typedef struct fc0ecd69_Wrap fc0ecd69_Wrap;
typedef struct fc0ecd69_Pt fc0ecd69_Pt;
typedef struct fc0ecd69_AlwaysEq fc0ecd69_AlwaysEq;
typedef struct fc0ecd69_Holder fc0ecd69_Holder;
typedef struct fc0ecd69__closure_1 fc0ecd69__closure_1;
typedef struct fc0ecd69__closure_2 fc0ecd69__closure_2;
typedef struct clux_slice_i32 {
  int32_t *ptr;
  size_t len;
} clux_slice_i32;

typedef bool (*clux_fn_bool_ptr_fc0ecd69__closure_1_ptr_fc0ecd69_Pt_ptr_fc0ecd69_Pt)(cluxrt_env_t *, fc0ecd69__closure_1 *, fc0ecd69_Pt *, fc0ecd69_Pt *);

typedef bool (*clux_fn_bool_ptr_fc0ecd69__closure_2_ptr_fc0ecd69_Holder_ptr_fc0ecd69_Holder)(cluxrt_env_t *, fc0ecd69__closure_2 *, fc0ecd69_Holder *, fc0ecd69_Holder *);

typedef struct clux_arr_4_i32 {
  int32_t data[4];
} clux_arr_4_i32;

struct fc0ecd69_Num {
  int32_t v;
};

struct fc0ecd69_Buf {
  clux_slice_i32 items;
};

struct fc0ecd69_Inner {
  int32_t n;
};

struct fc0ecd69_Wrap {
  fc0ecd69_Inner *inner;
};

struct fc0ecd69_Pt {
  int32_t x;
  int32_t y;
};

struct fc0ecd69_AlwaysEq {
  int32_t v;
};

struct fc0ecd69_Holder {
  fc0ecd69_AlwaysEq e;
  int32_t k;
};

struct fc0ecd69__closure_1 {
  clux_fn_bool_ptr_fc0ecd69__closure_1_ptr_fc0ecd69_Pt_ptr_fc0ecd69_Pt $callee;
};

struct fc0ecd69__closure_2 {
  clux_fn_bool_ptr_fc0ecd69__closure_2_ptr_fc0ecd69_Holder_ptr_fc0ecd69_Holder $callee;
};


/* Forward declarations for non-export functions (synthesized on the output side, not fed back into the parser). */
static bool fc0ecd69_Pt__eq(cluxrt_env_t *clux_env, fc0ecd69__closure_1 *$env, fc0ecd69_Pt *self, fc0ecd69_Pt *o);
static bool fc0ecd69_Holder__eq(cluxrt_env_t *clux_env, fc0ecd69__closure_2 *$env, fc0ecd69_Holder *self, fc0ecd69_Holder *o);
static fc0ecd69_Num fc0ecd69_Num___add__(cluxrt_env_t *clux_env, const fc0ecd69_Num *self, const fc0ecd69_Num *o);
static fc0ecd69_Num fc0ecd69_Num___sub__(cluxrt_env_t *clux_env, const fc0ecd69_Num *self, const fc0ecd69_Num *o);
static fc0ecd69_Num fc0ecd69_Num___mul__(cluxrt_env_t *clux_env, const fc0ecd69_Num *self, const fc0ecd69_Num *o);
static fc0ecd69_Num fc0ecd69_Num___div__(cluxrt_env_t *clux_env, const fc0ecd69_Num *self, const fc0ecd69_Num *o);
static fc0ecd69_Num fc0ecd69_Num___mod__(cluxrt_env_t *clux_env, const fc0ecd69_Num *self, const fc0ecd69_Num *o);
static fc0ecd69_Num fc0ecd69_Num___and__(cluxrt_env_t *clux_env, const fc0ecd69_Num *self, const fc0ecd69_Num *o);
static fc0ecd69_Num fc0ecd69_Num___or__(cluxrt_env_t *clux_env, const fc0ecd69_Num *self, const fc0ecd69_Num *o);
static fc0ecd69_Num fc0ecd69_Num___xor__(cluxrt_env_t *clux_env, const fc0ecd69_Num *self, const fc0ecd69_Num *o);
static fc0ecd69_Num fc0ecd69_Num___shl__(cluxrt_env_t *clux_env, const fc0ecd69_Num *self, const fc0ecd69_Num *o);
static fc0ecd69_Num fc0ecd69_Num___shr__(cluxrt_env_t *clux_env, const fc0ecd69_Num *self, const fc0ecd69_Num *o);
static fc0ecd69_Num fc0ecd69_Num___neg__(cluxrt_env_t *clux_env, const fc0ecd69_Num *self);
static fc0ecd69_Num fc0ecd69_Num___bnot__(cluxrt_env_t *clux_env, const fc0ecd69_Num *self);
static bool fc0ecd69_Num___not__(cluxrt_env_t *clux_env, const fc0ecd69_Num *self);
static bool fc0ecd69_Num___eq__(cluxrt_env_t *clux_env, const fc0ecd69_Num *self, const fc0ecd69_Num *o);
static bool fc0ecd69_Num___lt__(cluxrt_env_t *clux_env, const fc0ecd69_Num *self, const fc0ecd69_Num *o);
static bool fc0ecd69_Num___le__(cluxrt_env_t *clux_env, const fc0ecd69_Num *self, const fc0ecd69_Num *o);
static bool fc0ecd69_Num___gt__(cluxrt_env_t *clux_env, const fc0ecd69_Num *self, const fc0ecd69_Num *o);
static bool fc0ecd69_Num___ge__(cluxrt_env_t *clux_env, const fc0ecd69_Num *self, const fc0ecd69_Num *o);
static int32_t fc0ecd69_Num_twice(cluxrt_env_t *clux_env, int32_t x);
static void fc0ecd69_Num___init__(cluxrt_env_t *clux_env, fc0ecd69_Num *self, int32_t v);
static void fc0ecd69_Num___init_copy__(cluxrt_env_t *clux_env, fc0ecd69_Num *self, fc0ecd69_Num *o);
static void fc0ecd69_Num___assign__(cluxrt_env_t *clux_env, fc0ecd69_Num *self, fc0ecd69_Num *o);
static void fc0ecd69_Num___dispose__(cluxrt_env_t *clux_env, fc0ecd69_Num *self);
static size_t fc0ecd69_Buf___len__(cluxrt_env_t *clux_env, const fc0ecd69_Buf *self);
static int32_t *fc0ecd69_Buf___index__(cluxrt_env_t *clux_env, fc0ecd69_Buf *self, int32_t i);
static clux_slice_i32 fc0ecd69_Buf___slice__(cluxrt_env_t *clux_env, fc0ecd69_Buf *self, size_t lo, size_t hi);
static void fc0ecd69_Buf___init__(cluxrt_env_t *clux_env, fc0ecd69_Buf *self, clux_slice_i32 items);
static void fc0ecd69_Buf___init_copy__(cluxrt_env_t *clux_env, fc0ecd69_Buf *self, fc0ecd69_Buf *o);
static void fc0ecd69_Buf___assign__(cluxrt_env_t *clux_env, fc0ecd69_Buf *self, fc0ecd69_Buf *o);
static void fc0ecd69_Buf___dispose__(cluxrt_env_t *clux_env, fc0ecd69_Buf *self);
static fc0ecd69_Inner *fc0ecd69_Wrap___deref__(cluxrt_env_t *clux_env, const fc0ecd69_Wrap *self);
static void fc0ecd69_Wrap___init__(cluxrt_env_t *clux_env, fc0ecd69_Wrap *self, fc0ecd69_Inner *inner);
static void fc0ecd69_Wrap___init_copy__(cluxrt_env_t *clux_env, fc0ecd69_Wrap *self, fc0ecd69_Wrap *o);
static void fc0ecd69_Wrap___assign__(cluxrt_env_t *clux_env, fc0ecd69_Wrap *self, fc0ecd69_Wrap *o);
static void fc0ecd69_Wrap___dispose__(cluxrt_env_t *clux_env, fc0ecd69_Wrap *self);
static void fc0ecd69_Pt___init__(cluxrt_env_t *clux_env, fc0ecd69_Pt *self, int32_t x, int32_t y);
static void fc0ecd69_Pt___init_copy__(cluxrt_env_t *clux_env, fc0ecd69_Pt *self, fc0ecd69_Pt *o);
static void fc0ecd69_Pt___assign__(cluxrt_env_t *clux_env, fc0ecd69_Pt *self, fc0ecd69_Pt *o);
static void fc0ecd69_Pt___dispose__(cluxrt_env_t *clux_env, fc0ecd69_Pt *self);
static bool fc0ecd69_AlwaysEq___eq__(cluxrt_env_t *clux_env, const fc0ecd69_AlwaysEq *self, const fc0ecd69_AlwaysEq *o);
static void fc0ecd69_AlwaysEq___init__(cluxrt_env_t *clux_env, fc0ecd69_AlwaysEq *self, int32_t v);
static void fc0ecd69_AlwaysEq___init_copy__(cluxrt_env_t *clux_env, fc0ecd69_AlwaysEq *self, fc0ecd69_AlwaysEq *o);
static void fc0ecd69_AlwaysEq___assign__(cluxrt_env_t *clux_env, fc0ecd69_AlwaysEq *self, fc0ecd69_AlwaysEq *o);
static void fc0ecd69_AlwaysEq___dispose__(cluxrt_env_t *clux_env, fc0ecd69_AlwaysEq *self);
static void fc0ecd69__dispose_Num(cluxrt_env_t *clux_env, fc0ecd69_Num *self);
static void fc0ecd69__dispose_Pt(cluxrt_env_t *clux_env, fc0ecd69_Pt *self);
static void fc0ecd69__dispose_AlwaysEq(cluxrt_env_t *clux_env, fc0ecd69_AlwaysEq *self);
static void fc0ecd69__dispose_Holder(cluxrt_env_t *clux_env, fc0ecd69_Holder *self);
static void fc0ecd69__dispose_Buf(cluxrt_env_t *clux_env, fc0ecd69_Buf *self);
static void fc0ecd69__dispose_Wrap(cluxrt_env_t *clux_env, fc0ecd69_Wrap *self);
static fc0ecd69__closure_1 fc0ecd69_Pt__eq_m = {.$callee = fc0ecd69_Pt__eq};
static fc0ecd69__closure_2 fc0ecd69_Holder__eq_m = {.$callee = fc0ecd69_Holder__eq};
/* orig: main */
int32_t fc0ecd69_main(cluxrt_env_t *clux_env, clux_slice_str args) {
  (void)args;
  fc0ecd69_Num a = {0};
  fc0ecd69_Num___init__(clux_env, &(a), 12);
  fc0ecd69_Num b = {0};
  fc0ecd69_Num___init__(clux_env, &(b), 10);
  fc0ecd69_Num c = {0};
  fc0ecd69_Num___init__(clux_env, &(c), 5);
  int32_t total = 0;
  fc0ecd69_Num $tmp$0 = fc0ecd69_Num___add__(clux_env, &(a), &(b));
  total = total + ($tmp$0).v;
  fc0ecd69__dispose_Num(clux_env, &($tmp$0));
  fc0ecd69_Num $tmp$1 = fc0ecd69_Num___sub__(clux_env, &(a), &(b));
  total = total + ($tmp$1).v;
  fc0ecd69__dispose_Num(clux_env, &($tmp$1));
  fc0ecd69_Num $tmp$2 = fc0ecd69_Num___mul__(clux_env, &(a), &(b));
  total = total + ($tmp$2).v;
  fc0ecd69__dispose_Num(clux_env, &($tmp$2));
  fc0ecd69_Num $tmp$3 = fc0ecd69_Num___div__(clux_env, &(a), &(b));
  total = total + ($tmp$3).v;
  fc0ecd69__dispose_Num(clux_env, &($tmp$3));
  fc0ecd69_Num $tmp$4 = fc0ecd69_Num___mod__(clux_env, &(a), &(b));
  total = total + ($tmp$4).v;
  fc0ecd69__dispose_Num(clux_env, &($tmp$4));
  fc0ecd69_Num $tmp$5 = fc0ecd69_Num___and__(clux_env, &(a), &(b));
  total = total + ($tmp$5).v;
  fc0ecd69__dispose_Num(clux_env, &($tmp$5));
  fc0ecd69_Num $tmp$6 = fc0ecd69_Num___or__(clux_env, &(a), &(b));
  total = total + ($tmp$6).v;
  fc0ecd69__dispose_Num(clux_env, &($tmp$6));
  fc0ecd69_Num $tmp$7 = fc0ecd69_Num___xor__(clux_env, &(a), &(b));
  total = total + ($tmp$7).v;
  fc0ecd69__dispose_Num(clux_env, &($tmp$7));
  fc0ecd69_Num $tmp$8 = fc0ecd69_Num___shl__(clux_env, &(a), &(b));
  total = total + ($tmp$8).v;
  fc0ecd69__dispose_Num(clux_env, &($tmp$8));
  fc0ecd69_Num $tmp$9 = fc0ecd69_Num___shr__(clux_env, &(a), &(b));
  total = total + ($tmp$9).v;
  fc0ecd69__dispose_Num(clux_env, &($tmp$9));
  fc0ecd69_Num $tmp$10 = fc0ecd69_Num___neg__(clux_env, &(a));
  total = total + ($tmp$10).v;
  fc0ecd69__dispose_Num(clux_env, &($tmp$10));
  fc0ecd69_Num $tmp$11 = fc0ecd69_Num___bnot__(clux_env, &(a));
  total = total + ($tmp$11).v;
  fc0ecd69__dispose_Num(clux_env, &($tmp$11));
  if (fc0ecd69_Num___not__(clux_env, &(a))) {
    total = total + 1;
  }
  if (fc0ecd69_Num___lt__(clux_env, &(c), &(a))) {
    total = total + 1;
  }
  if (fc0ecd69_Num___le__(clux_env, &(c), &(c))) {
    total = total + 2;
  }
  if (fc0ecd69_Num___gt__(clux_env, &(a), &(c))) {
    total = total + 4;
  }
  if (fc0ecd69_Num___ge__(clux_env, &(a), &(a))) {
    total = total + 8;
  }
  if (!fc0ecd69_Num___eq__(clux_env, &(a), &(b))) {
    total = total + 16;
  }
  if (fc0ecd69_Num___eq__(clux_env, &(a), &(a))) {
    total = total + 32;
  }
  total = total + fc0ecd69_Num_twice(clux_env, 3);
  fc0ecd69_Pt p = {0};
  fc0ecd69_Pt___init__(clux_env, &(p), 1, 2);
  fc0ecd69_Pt q = {0};
  fc0ecd69_Pt___init__(clux_env, &(q), 1, 2);
  if (fc0ecd69_Pt__eq_m.$callee(clux_env, &(fc0ecd69_Pt__eq_m), &(p), &(q))) {
    total = total + 64;
  }
  fc0ecd69_AlwaysEq $tmp$init$0 = {0};
  fc0ecd69_AlwaysEq___init__(clux_env, &($tmp$init$0), 1);
  fc0ecd69_Holder h1 = {.e = $tmp$init$0, .k = 7};
  fc0ecd69_AlwaysEq $tmp$init$1 = {0};
  fc0ecd69_AlwaysEq___init__(clux_env, &($tmp$init$1), 2);
  fc0ecd69_Holder h2 = {.e = $tmp$init$1, .k = 7};
  if (fc0ecd69_Holder__eq_m.$callee(clux_env, &(fc0ecd69_Holder__eq_m), &(h1), &(h2))) {
    total = total + 128;
  }
  clux_arr_4_i32 raw = {1, 2, 3, 4};
  fc0ecd69_Buf buf = {0};
  fc0ecd69_Buf___init__(clux_env, &(buf), (clux_slice_i32){ (raw).data + 0, (size_t)(4 - 0) });
  total = total + (int32_t)(fc0ecd69_Buf___len__(clux_env, &(buf)));
  total = total + (*fc0ecd69_Buf___index__(clux_env, &(buf), 1));
  (*fc0ecd69_Buf___index__(clux_env, &(buf), 1)) = 20;
  total = total + (*fc0ecd69_Buf___index__(clux_env, &(buf), 1));
  clux_slice_i32 mid = fc0ecd69_Buf___slice__(clux_env, &(buf), 1, 3);
  total = total + (mid).ptr[cluxrt_check_index((mid).len, (size_t)(0))];
  fc0ecd69_Inner inner = {.n = 42};
  fc0ecd69_Wrap w = {0};
  fc0ecd69_Wrap___init__(clux_env, &(w), &(inner));
  total = total + ((*fc0ecd69_Wrap___deref__(clux_env, &(w)))).n;
  total = total + ((*fc0ecd69_Wrap___deref__(clux_env, &(w)))).n;
  fc0ecd69_Num a2 = {0};
  fc0ecd69_Num___init_copy__(clux_env, &(a2), &(a));
  fc0ecd69_Num___assign__(clux_env, &(a2), &(b));
  total = total + a2.v;
  fc0ecd69_Buf buf2 = {0};
  fc0ecd69_Buf___init_copy__(clux_env, &(buf2), &(buf));
  fc0ecd69_Buf___assign__(clux_env, &(buf2), &(buf));
  total = total + (*fc0ecd69_Buf___index__(clux_env, &(buf2), 0));
  fc0ecd69_Wrap w2 = {0};
  fc0ecd69_Wrap___init_copy__(clux_env, &(w2), &(w));
  fc0ecd69_Wrap___assign__(clux_env, &(w2), &(w));
  total = total + ((*fc0ecd69_Wrap___deref__(clux_env, &(w2)))).n;
  fc0ecd69_Pt p2 = {0};
  fc0ecd69_Pt___init_copy__(clux_env, &(p2), &(p));
  fc0ecd69_Pt___assign__(clux_env, &(p2), &(q));
  if (fc0ecd69_Pt__eq_m.$callee(clux_env, &(fc0ecd69_Pt__eq_m), &(p2), &(q))) {
    total = total + 256;
  }
  fc0ecd69_AlwaysEq e1 = {0};
  fc0ecd69_AlwaysEq___init__(clux_env, &(e1), 3);
  fc0ecd69_AlwaysEq e2 = {0};
  fc0ecd69_AlwaysEq___init_copy__(clux_env, &(e2), &(e1));
  fc0ecd69_AlwaysEq___assign__(clux_env, &(e2), &(e1));
  if (fc0ecd69_AlwaysEq___eq__(clux_env, &(e2), &(e1))) {
    total = total + 512;
  }
  fc0ecd69__dispose_AlwaysEq(clux_env, &(e2));
  fc0ecd69__dispose_AlwaysEq(clux_env, &(e1));
  fc0ecd69__dispose_Pt(clux_env, &(p2));
  fc0ecd69__dispose_Wrap(clux_env, &(w2));
  fc0ecd69__dispose_Buf(clux_env, &(buf2));
  fc0ecd69__dispose_Num(clux_env, &(a2));
  fc0ecd69__dispose_Wrap(clux_env, &(w));
  fc0ecd69__dispose_Buf(clux_env, &(buf));
  fc0ecd69__dispose_AlwaysEq(clux_env, &($tmp$init$1));
  fc0ecd69__dispose_Holder(clux_env, &(h2));
  fc0ecd69__dispose_AlwaysEq(clux_env, &($tmp$init$0));
  fc0ecd69__dispose_Holder(clux_env, &(h1));
  fc0ecd69__dispose_Pt(clux_env, &(q));
  fc0ecd69__dispose_Pt(clux_env, &(p));
  fc0ecd69__dispose_Num(clux_env, &(c));
  fc0ecd69__dispose_Num(clux_env, &(b));
  fc0ecd69__dispose_Num(clux_env, &(a));
  return total % 251;
}

/* orig: $f$46 */
static bool fc0ecd69_Pt__eq(cluxrt_env_t *clux_env, fc0ecd69__closure_1 *$env, fc0ecd69_Pt *self, fc0ecd69_Pt *o) {
  (void)clux_env;
  (void)$env;
  return self->x == o->x && self->y == o->y;
}

/* orig: $f$47 */
static bool fc0ecd69_Holder__eq(cluxrt_env_t *clux_env, fc0ecd69__closure_2 *$env, fc0ecd69_Holder *self, fc0ecd69_Holder *o) {
  (void)$env;
  return fc0ecd69_AlwaysEq___eq__(clux_env, &(self->e), &(o->e)) && self->k == o->k;
}

/* orig: __add__ */
static fc0ecd69_Num fc0ecd69_Num___add__(cluxrt_env_t *clux_env, const fc0ecd69_Num *self, const fc0ecd69_Num *o) {
  fc0ecd69_Num $tmp$init$2 = {0};
  fc0ecd69_Num___init__(clux_env, &($tmp$init$2), self->v + o->v);
  return $tmp$init$2;
}

/* orig: __sub__ */
static fc0ecd69_Num fc0ecd69_Num___sub__(cluxrt_env_t *clux_env, const fc0ecd69_Num *self, const fc0ecd69_Num *o) {
  fc0ecd69_Num $tmp$init$3 = {0};
  fc0ecd69_Num___init__(clux_env, &($tmp$init$3), self->v - o->v);
  return $tmp$init$3;
}

/* orig: __mul__ */
static fc0ecd69_Num fc0ecd69_Num___mul__(cluxrt_env_t *clux_env, const fc0ecd69_Num *self, const fc0ecd69_Num *o) {
  fc0ecd69_Num $tmp$init$4 = {0};
  fc0ecd69_Num___init__(clux_env, &($tmp$init$4), self->v * o->v);
  return $tmp$init$4;
}

/* orig: __div__ */
static fc0ecd69_Num fc0ecd69_Num___div__(cluxrt_env_t *clux_env, const fc0ecd69_Num *self, const fc0ecd69_Num *o) {
  fc0ecd69_Num $tmp$init$5 = {0};
  fc0ecd69_Num___init__(clux_env, &($tmp$init$5), self->v / o->v);
  return $tmp$init$5;
}

/* orig: __mod__ */
static fc0ecd69_Num fc0ecd69_Num___mod__(cluxrt_env_t *clux_env, const fc0ecd69_Num *self, const fc0ecd69_Num *o) {
  fc0ecd69_Num $tmp$init$6 = {0};
  fc0ecd69_Num___init__(clux_env, &($tmp$init$6), self->v % o->v);
  return $tmp$init$6;
}

/* orig: __and__ */
static fc0ecd69_Num fc0ecd69_Num___and__(cluxrt_env_t *clux_env, const fc0ecd69_Num *self, const fc0ecd69_Num *o) {
  fc0ecd69_Num $tmp$init$7 = {0};
  fc0ecd69_Num___init__(clux_env, &($tmp$init$7), self->v & o->v);
  return $tmp$init$7;
}

/* orig: __or__ */
static fc0ecd69_Num fc0ecd69_Num___or__(cluxrt_env_t *clux_env, const fc0ecd69_Num *self, const fc0ecd69_Num *o) {
  fc0ecd69_Num $tmp$init$8 = {0};
  fc0ecd69_Num___init__(clux_env, &($tmp$init$8), self->v | o->v);
  return $tmp$init$8;
}

/* orig: __xor__ */
static fc0ecd69_Num fc0ecd69_Num___xor__(cluxrt_env_t *clux_env, const fc0ecd69_Num *self, const fc0ecd69_Num *o) {
  fc0ecd69_Num $tmp$init$9 = {0};
  fc0ecd69_Num___init__(clux_env, &($tmp$init$9), self->v ^ o->v);
  return $tmp$init$9;
}

/* orig: __shl__ */
static fc0ecd69_Num fc0ecd69_Num___shl__(cluxrt_env_t *clux_env, const fc0ecd69_Num *self, const fc0ecd69_Num *o) {
  fc0ecd69_Num $tmp$init$10 = {0};
  fc0ecd69_Num___init__(clux_env, &($tmp$init$10), self->v << o->v);
  return $tmp$init$10;
}

/* orig: __shr__ */
static fc0ecd69_Num fc0ecd69_Num___shr__(cluxrt_env_t *clux_env, const fc0ecd69_Num *self, const fc0ecd69_Num *o) {
  fc0ecd69_Num $tmp$init$11 = {0};
  fc0ecd69_Num___init__(clux_env, &($tmp$init$11), self->v >> o->v);
  return $tmp$init$11;
}

/* orig: __neg__ */
static fc0ecd69_Num fc0ecd69_Num___neg__(cluxrt_env_t *clux_env, const fc0ecd69_Num *self) {
  fc0ecd69_Num $tmp$init$12 = {0};
  fc0ecd69_Num___init__(clux_env, &($tmp$init$12), -self->v);
  return $tmp$init$12;
}

/* orig: __bnot__ */
static fc0ecd69_Num fc0ecd69_Num___bnot__(cluxrt_env_t *clux_env, const fc0ecd69_Num *self) {
  fc0ecd69_Num $tmp$init$13 = {0};
  fc0ecd69_Num___init__(clux_env, &($tmp$init$13), ~self->v);
  return $tmp$init$13;
}

/* orig: __not__ */
static bool fc0ecd69_Num___not__(cluxrt_env_t *clux_env, const fc0ecd69_Num *self) {
  (void)clux_env;
  return self->v == 0;
}

/* orig: __eq__ */
static bool fc0ecd69_Num___eq__(cluxrt_env_t *clux_env, const fc0ecd69_Num *self, const fc0ecd69_Num *o) {
  (void)clux_env;
  return self->v == o->v;
}

/* orig: __lt__ */
static bool fc0ecd69_Num___lt__(cluxrt_env_t *clux_env, const fc0ecd69_Num *self, const fc0ecd69_Num *o) {
  (void)clux_env;
  return self->v < o->v;
}

/* orig: __le__ */
static bool fc0ecd69_Num___le__(cluxrt_env_t *clux_env, const fc0ecd69_Num *self, const fc0ecd69_Num *o) {
  (void)clux_env;
  return self->v <= o->v;
}

/* orig: __gt__ */
static bool fc0ecd69_Num___gt__(cluxrt_env_t *clux_env, const fc0ecd69_Num *self, const fc0ecd69_Num *o) {
  (void)clux_env;
  return self->v > o->v;
}

/* orig: __ge__ */
static bool fc0ecd69_Num___ge__(cluxrt_env_t *clux_env, const fc0ecd69_Num *self, const fc0ecd69_Num *o) {
  (void)clux_env;
  return self->v >= o->v;
}

/* orig: twice */
static int32_t fc0ecd69_Num_twice(cluxrt_env_t *clux_env, int32_t x) {
  (void)clux_env;
  return x * 2;
}

/* orig: __init__ */
static void fc0ecd69_Num___init__(cluxrt_env_t *clux_env, fc0ecd69_Num *self, int32_t v) {
  (void)clux_env;
  self->v = v;
}

/* orig: __init_copy__ */
static void fc0ecd69_Num___init_copy__(cluxrt_env_t *clux_env, fc0ecd69_Num *self, fc0ecd69_Num *o) {
  (void)clux_env;
  self->v = o->v;
}

/* orig: __assign__ */
static void fc0ecd69_Num___assign__(cluxrt_env_t *clux_env, fc0ecd69_Num *self, fc0ecd69_Num *o) {
  (void)clux_env;
  self->v = o->v;
}

/* orig: __dispose__ */
static void fc0ecd69_Num___dispose__(cluxrt_env_t *clux_env, fc0ecd69_Num *self) {
  (void)clux_env;
  (void)self;
}

/* orig: __len__ */
static size_t fc0ecd69_Buf___len__(cluxrt_env_t *clux_env, const fc0ecd69_Buf *self) {
  (void)clux_env;
  return (self->items).len;
}

/* orig: __index__ */
static int32_t *fc0ecd69_Buf___index__(cluxrt_env_t *clux_env, fc0ecd69_Buf *self, int32_t i) {
  (void)clux_env;
  return &((self->items).ptr[cluxrt_check_index((self->items).len, (size_t)(i))]);
}

/* orig: __slice__ */
static clux_slice_i32 fc0ecd69_Buf___slice__(cluxrt_env_t *clux_env, fc0ecd69_Buf *self, size_t lo, size_t hi) {
  (void)clux_env;
  return (clux_slice_i32){ (self->items).ptr + lo, (size_t)(hi - lo) };
}

/* orig: __init__ */
static void fc0ecd69_Buf___init__(cluxrt_env_t *clux_env, fc0ecd69_Buf *self, clux_slice_i32 items) {
  (void)clux_env;
  self->items = items;
}

/* orig: __init_copy__ */
static void fc0ecd69_Buf___init_copy__(cluxrt_env_t *clux_env, fc0ecd69_Buf *self, fc0ecd69_Buf *o) {
  (void)clux_env;
  self->items = o->items;
}

/* orig: __assign__ */
static void fc0ecd69_Buf___assign__(cluxrt_env_t *clux_env, fc0ecd69_Buf *self, fc0ecd69_Buf *o) {
  (void)clux_env;
  self->items = o->items;
}

/* orig: __dispose__ */
static void fc0ecd69_Buf___dispose__(cluxrt_env_t *clux_env, fc0ecd69_Buf *self) {
  (void)clux_env;
  (void)self;
}

/* orig: __deref__ */
static fc0ecd69_Inner *fc0ecd69_Wrap___deref__(cluxrt_env_t *clux_env, const fc0ecd69_Wrap *self) {
  (void)clux_env;
  return self->inner;
}

/* orig: __init__ */
static void fc0ecd69_Wrap___init__(cluxrt_env_t *clux_env, fc0ecd69_Wrap *self, fc0ecd69_Inner *inner) {
  (void)clux_env;
  self->inner = inner;
}

/* orig: __init_copy__ */
static void fc0ecd69_Wrap___init_copy__(cluxrt_env_t *clux_env, fc0ecd69_Wrap *self, fc0ecd69_Wrap *o) {
  (void)clux_env;
  self->inner = o->inner;
}

/* orig: __assign__ */
static void fc0ecd69_Wrap___assign__(cluxrt_env_t *clux_env, fc0ecd69_Wrap *self, fc0ecd69_Wrap *o) {
  (void)clux_env;
  self->inner = o->inner;
}

/* orig: __dispose__ */
static void fc0ecd69_Wrap___dispose__(cluxrt_env_t *clux_env, fc0ecd69_Wrap *self) {
  (void)clux_env;
  (void)self;
}

/* orig: __init__ */
static void fc0ecd69_Pt___init__(cluxrt_env_t *clux_env, fc0ecd69_Pt *self, int32_t x, int32_t y) {
  (void)clux_env;
  self->x = x;
  self->y = y;
}

/* orig: __init_copy__ */
static void fc0ecd69_Pt___init_copy__(cluxrt_env_t *clux_env, fc0ecd69_Pt *self, fc0ecd69_Pt *o) {
  (void)clux_env;
  self->x = o->x;
  self->y = o->y;
}

/* orig: __assign__ */
static void fc0ecd69_Pt___assign__(cluxrt_env_t *clux_env, fc0ecd69_Pt *self, fc0ecd69_Pt *o) {
  (void)clux_env;
  self->x = o->x;
  self->y = o->y;
}

/* orig: __dispose__ */
static void fc0ecd69_Pt___dispose__(cluxrt_env_t *clux_env, fc0ecd69_Pt *self) {
  (void)clux_env;
  (void)self;
}

/* orig: __eq__ */
static bool fc0ecd69_AlwaysEq___eq__(cluxrt_env_t *clux_env, const fc0ecd69_AlwaysEq *self, const fc0ecd69_AlwaysEq *o) {
  (void)clux_env;
  (void)self;
  (void)o;
  return true;
}

/* orig: __init__ */
static void fc0ecd69_AlwaysEq___init__(cluxrt_env_t *clux_env, fc0ecd69_AlwaysEq *self, int32_t v) {
  (void)clux_env;
  self->v = v;
}

/* orig: __init_copy__ */
static void fc0ecd69_AlwaysEq___init_copy__(cluxrt_env_t *clux_env, fc0ecd69_AlwaysEq *self, fc0ecd69_AlwaysEq *o) {
  (void)clux_env;
  self->v = o->v;
}

/* orig: __assign__ */
static void fc0ecd69_AlwaysEq___assign__(cluxrt_env_t *clux_env, fc0ecd69_AlwaysEq *self, fc0ecd69_AlwaysEq *o) {
  (void)clux_env;
  self->v = o->v;
}

/* orig: __dispose__ */
static void fc0ecd69_AlwaysEq___dispose__(cluxrt_env_t *clux_env, fc0ecd69_AlwaysEq *self) {
  (void)clux_env;
  (void)self;
}

/* orig: $dispose$Num */
static void fc0ecd69__dispose_Num(cluxrt_env_t *clux_env, fc0ecd69_Num *self) {
  fc0ecd69_Num___dispose__(clux_env, self);
}

/* orig: $dispose$Pt */
static void fc0ecd69__dispose_Pt(cluxrt_env_t *clux_env, fc0ecd69_Pt *self) {
  fc0ecd69_Pt___dispose__(clux_env, self);
}

/* orig: $dispose$AlwaysEq */
static void fc0ecd69__dispose_AlwaysEq(cluxrt_env_t *clux_env, fc0ecd69_AlwaysEq *self) {
  fc0ecd69_AlwaysEq___dispose__(clux_env, self);
}

/* orig: $dispose$Holder */
static void fc0ecd69__dispose_Holder(cluxrt_env_t *clux_env, fc0ecd69_Holder *self) {
  fc0ecd69__dispose_AlwaysEq(clux_env, &(self->e));
}

/* orig: $dispose$Buf */
static void fc0ecd69__dispose_Buf(cluxrt_env_t *clux_env, fc0ecd69_Buf *self) {
  fc0ecd69_Buf___dispose__(clux_env, self);
}

/* orig: $dispose$Wrap */
static void fc0ecd69__dispose_Wrap(cluxrt_env_t *clux_env, fc0ecd69_Wrap *self) {
  fc0ecd69_Wrap___dispose__(clux_env, self);
}

int32_t cluxrt_entry(cluxrt_env_t *env) {
  clux_slice_str args = {(const char **)cluxrt_env_argv(env), (size_t)cluxrt_env_argc(env)};
  return fc0ecd69_main(env, args);
}
