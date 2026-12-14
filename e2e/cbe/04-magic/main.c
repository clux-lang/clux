#include "main.h"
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

typedef bool (*clux_fn_bool_ptr_fc0ecd69__closure_1_ptr_fc0ecd69_Pt_ptr_fc0ecd69_Pt)(fc0ecd69__closure_1 *, fc0ecd69_Pt *, fc0ecd69_Pt *);

typedef bool (*clux_fn_bool_ptr_fc0ecd69__closure_2_ptr_fc0ecd69_Holder_ptr_fc0ecd69_Holder)(fc0ecd69__closure_2 *, fc0ecd69_Holder *, fc0ecd69_Holder *);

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
static bool fc0ecd69_Pt__eq(fc0ecd69__closure_1 *$env, fc0ecd69_Pt *self, fc0ecd69_Pt *o);
static bool fc0ecd69_Holder__eq(fc0ecd69__closure_2 *$env, fc0ecd69_Holder *self, fc0ecd69_Holder *o);
static fc0ecd69_Num fc0ecd69_Num___add__(const fc0ecd69_Num *self, const fc0ecd69_Num *o);
static fc0ecd69_Num fc0ecd69_Num___sub__(const fc0ecd69_Num *self, const fc0ecd69_Num *o);
static fc0ecd69_Num fc0ecd69_Num___mul__(const fc0ecd69_Num *self, const fc0ecd69_Num *o);
static fc0ecd69_Num fc0ecd69_Num___div__(const fc0ecd69_Num *self, const fc0ecd69_Num *o);
static fc0ecd69_Num fc0ecd69_Num___mod__(const fc0ecd69_Num *self, const fc0ecd69_Num *o);
static fc0ecd69_Num fc0ecd69_Num___and__(const fc0ecd69_Num *self, const fc0ecd69_Num *o);
static fc0ecd69_Num fc0ecd69_Num___or__(const fc0ecd69_Num *self, const fc0ecd69_Num *o);
static fc0ecd69_Num fc0ecd69_Num___xor__(const fc0ecd69_Num *self, const fc0ecd69_Num *o);
static fc0ecd69_Num fc0ecd69_Num___shl__(const fc0ecd69_Num *self, const fc0ecd69_Num *o);
static fc0ecd69_Num fc0ecd69_Num___shr__(const fc0ecd69_Num *self, const fc0ecd69_Num *o);
static fc0ecd69_Num fc0ecd69_Num___neg__(const fc0ecd69_Num *self);
static fc0ecd69_Num fc0ecd69_Num___bnot__(const fc0ecd69_Num *self);
static bool fc0ecd69_Num___not__(const fc0ecd69_Num *self);
static bool fc0ecd69_Num___eq__(const fc0ecd69_Num *self, const fc0ecd69_Num *o);
static bool fc0ecd69_Num___lt__(const fc0ecd69_Num *self, const fc0ecd69_Num *o);
static bool fc0ecd69_Num___le__(const fc0ecd69_Num *self, const fc0ecd69_Num *o);
static bool fc0ecd69_Num___gt__(const fc0ecd69_Num *self, const fc0ecd69_Num *o);
static bool fc0ecd69_Num___ge__(const fc0ecd69_Num *self, const fc0ecd69_Num *o);
static int32_t fc0ecd69_Num_twice(int32_t x);
static void fc0ecd69_Num___init__(fc0ecd69_Num *self, int32_t v);
static void fc0ecd69_Num___init_copy__(fc0ecd69_Num *self, fc0ecd69_Num *o);
static void fc0ecd69_Num___assign__(fc0ecd69_Num *self, fc0ecd69_Num *o);
static void fc0ecd69_Num___dispose__(fc0ecd69_Num *self);
static size_t fc0ecd69_Buf___len__(const fc0ecd69_Buf *self);
static int32_t *fc0ecd69_Buf___index__(fc0ecd69_Buf *self, int32_t i);
static clux_slice_i32 fc0ecd69_Buf___slice__(fc0ecd69_Buf *self, size_t lo, size_t hi);
static void fc0ecd69_Buf___init__(fc0ecd69_Buf *self, clux_slice_i32 items);
static void fc0ecd69_Buf___init_copy__(fc0ecd69_Buf *self, fc0ecd69_Buf *o);
static void fc0ecd69_Buf___assign__(fc0ecd69_Buf *self, fc0ecd69_Buf *o);
static void fc0ecd69_Buf___dispose__(fc0ecd69_Buf *self);
static fc0ecd69_Inner *fc0ecd69_Wrap___deref__(const fc0ecd69_Wrap *self);
static void fc0ecd69_Wrap___init__(fc0ecd69_Wrap *self, fc0ecd69_Inner *inner);
static void fc0ecd69_Wrap___init_copy__(fc0ecd69_Wrap *self, fc0ecd69_Wrap *o);
static void fc0ecd69_Wrap___assign__(fc0ecd69_Wrap *self, fc0ecd69_Wrap *o);
static void fc0ecd69_Wrap___dispose__(fc0ecd69_Wrap *self);
static void fc0ecd69_Pt___init__(fc0ecd69_Pt *self, int32_t x, int32_t y);
static void fc0ecd69_Pt___init_copy__(fc0ecd69_Pt *self, fc0ecd69_Pt *o);
static void fc0ecd69_Pt___assign__(fc0ecd69_Pt *self, fc0ecd69_Pt *o);
static void fc0ecd69_Pt___dispose__(fc0ecd69_Pt *self);
static bool fc0ecd69_AlwaysEq___eq__(const fc0ecd69_AlwaysEq *self, const fc0ecd69_AlwaysEq *o);
static void fc0ecd69_AlwaysEq___init__(fc0ecd69_AlwaysEq *self, int32_t v);
static void fc0ecd69_AlwaysEq___init_copy__(fc0ecd69_AlwaysEq *self, fc0ecd69_AlwaysEq *o);
static void fc0ecd69_AlwaysEq___assign__(fc0ecd69_AlwaysEq *self, fc0ecd69_AlwaysEq *o);
static void fc0ecd69_AlwaysEq___dispose__(fc0ecd69_AlwaysEq *self);
static void fc0ecd69__dispose_Num(fc0ecd69_Num *self);
static void fc0ecd69__dispose_Pt(fc0ecd69_Pt *self);
static void fc0ecd69__dispose_AlwaysEq(fc0ecd69_AlwaysEq *self);
static void fc0ecd69__dispose_Holder(fc0ecd69_Holder *self);
static void fc0ecd69__dispose_Buf(fc0ecd69_Buf *self);
static void fc0ecd69__dispose_Wrap(fc0ecd69_Wrap *self);
static fc0ecd69__closure_1 fc0ecd69_Pt__eq_m = {.$callee = fc0ecd69_Pt__eq};
static fc0ecd69__closure_2 fc0ecd69_Holder__eq_m = {.$callee = fc0ecd69_Holder__eq};
int32_t fc0ecd69_main(clux_slice_str args) {
  (void)args;
  fc0ecd69_Num a = {0};
  fc0ecd69_Num___init__(&(a), 12);
  fc0ecd69_Num b = {0};
  fc0ecd69_Num___init__(&(b), 10);
  fc0ecd69_Num c = {0};
  fc0ecd69_Num___init__(&(c), 5);
  int32_t total = 0;
  fc0ecd69_Num $tmp$0 = fc0ecd69_Num___add__(&(a), &(b));
  total = total + ($tmp$0).v;
  fc0ecd69__dispose_Num(&($tmp$0));
  fc0ecd69_Num $tmp$1 = fc0ecd69_Num___sub__(&(a), &(b));
  total = total + ($tmp$1).v;
  fc0ecd69__dispose_Num(&($tmp$1));
  fc0ecd69_Num $tmp$2 = fc0ecd69_Num___mul__(&(a), &(b));
  total = total + ($tmp$2).v;
  fc0ecd69__dispose_Num(&($tmp$2));
  fc0ecd69_Num $tmp$3 = fc0ecd69_Num___div__(&(a), &(b));
  total = total + ($tmp$3).v;
  fc0ecd69__dispose_Num(&($tmp$3));
  fc0ecd69_Num $tmp$4 = fc0ecd69_Num___mod__(&(a), &(b));
  total = total + ($tmp$4).v;
  fc0ecd69__dispose_Num(&($tmp$4));
  fc0ecd69_Num $tmp$5 = fc0ecd69_Num___and__(&(a), &(b));
  total = total + ($tmp$5).v;
  fc0ecd69__dispose_Num(&($tmp$5));
  fc0ecd69_Num $tmp$6 = fc0ecd69_Num___or__(&(a), &(b));
  total = total + ($tmp$6).v;
  fc0ecd69__dispose_Num(&($tmp$6));
  fc0ecd69_Num $tmp$7 = fc0ecd69_Num___xor__(&(a), &(b));
  total = total + ($tmp$7).v;
  fc0ecd69__dispose_Num(&($tmp$7));
  fc0ecd69_Num $tmp$8 = fc0ecd69_Num___shl__(&(a), &(b));
  total = total + ($tmp$8).v;
  fc0ecd69__dispose_Num(&($tmp$8));
  fc0ecd69_Num $tmp$9 = fc0ecd69_Num___shr__(&(a), &(b));
  total = total + ($tmp$9).v;
  fc0ecd69__dispose_Num(&($tmp$9));
  fc0ecd69_Num $tmp$10 = fc0ecd69_Num___neg__(&(a));
  total = total + ($tmp$10).v;
  fc0ecd69__dispose_Num(&($tmp$10));
  fc0ecd69_Num $tmp$11 = fc0ecd69_Num___bnot__(&(a));
  total = total + ($tmp$11).v;
  fc0ecd69__dispose_Num(&($tmp$11));
  if (fc0ecd69_Num___not__(&(a))) {
    total = total + 1;
  }
  if (fc0ecd69_Num___lt__(&(c), &(a))) {
    total = total + 1;
  }
  if (fc0ecd69_Num___le__(&(c), &(c))) {
    total = total + 2;
  }
  if (fc0ecd69_Num___gt__(&(a), &(c))) {
    total = total + 4;
  }
  if (fc0ecd69_Num___ge__(&(a), &(a))) {
    total = total + 8;
  }
  if (!fc0ecd69_Num___eq__(&(a), &(b))) {
    total = total + 16;
  }
  if (fc0ecd69_Num___eq__(&(a), &(a))) {
    total = total + 32;
  }
  total = total + fc0ecd69_Num_twice(3);
  fc0ecd69_Pt p = {0};
  fc0ecd69_Pt___init__(&(p), 1, 2);
  fc0ecd69_Pt q = {0};
  fc0ecd69_Pt___init__(&(q), 1, 2);
  if (fc0ecd69_Pt__eq_m.$callee(&(fc0ecd69_Pt__eq_m), &(p), &(q))) {
    total = total + 64;
  }
  fc0ecd69_AlwaysEq $tmp$init$0 = {0};
  fc0ecd69_AlwaysEq___init__(&($tmp$init$0), 1);
  fc0ecd69_Holder h1 = {.e = $tmp$init$0, .k = 7};
  fc0ecd69_AlwaysEq $tmp$init$1 = {0};
  fc0ecd69_AlwaysEq___init__(&($tmp$init$1), 2);
  fc0ecd69_Holder h2 = {.e = $tmp$init$1, .k = 7};
  if (fc0ecd69_Holder__eq_m.$callee(&(fc0ecd69_Holder__eq_m), &(h1), &(h2))) {
    total = total + 128;
  }
  clux_arr_4_i32 raw = {1, 2, 3, 4};
  fc0ecd69_Buf buf = {0};
  fc0ecd69_Buf___init__(&(buf), (clux_slice_i32){ (raw).data + 0, (size_t)(4 - 0) });
  total = total + (int32_t)(fc0ecd69_Buf___len__(&(buf)));
  total = total + (*fc0ecd69_Buf___index__(&(buf), 1));
  (*fc0ecd69_Buf___index__(&(buf), 1)) = 20;
  total = total + (*fc0ecd69_Buf___index__(&(buf), 1));
  clux_slice_i32 mid = fc0ecd69_Buf___slice__(&(buf), 1, 3);
  total = total + (mid).ptr[cluxrt_check_index((mid).len, (size_t)(0))];
  fc0ecd69_Inner inner = {.n = 42};
  fc0ecd69_Wrap w = {0};
  fc0ecd69_Wrap___init__(&(w), &(inner));
  total = total + ((*fc0ecd69_Wrap___deref__(&(w)))).n;
  total = total + ((*fc0ecd69_Wrap___deref__(&(w)))).n;
  fc0ecd69_Num a2 = {0};
  fc0ecd69_Num___init_copy__(&(a2), &(a));
  fc0ecd69_Num___assign__(&(a2), &(b));
  total = total + a2.v;
  fc0ecd69_Buf buf2 = {0};
  fc0ecd69_Buf___init_copy__(&(buf2), &(buf));
  fc0ecd69_Buf___assign__(&(buf2), &(buf));
  total = total + (*fc0ecd69_Buf___index__(&(buf2), 0));
  fc0ecd69_Wrap w2 = {0};
  fc0ecd69_Wrap___init_copy__(&(w2), &(w));
  fc0ecd69_Wrap___assign__(&(w2), &(w));
  total = total + ((*fc0ecd69_Wrap___deref__(&(w2)))).n;
  fc0ecd69_Pt p2 = {0};
  fc0ecd69_Pt___init_copy__(&(p2), &(p));
  fc0ecd69_Pt___assign__(&(p2), &(q));
  if (fc0ecd69_Pt__eq_m.$callee(&(fc0ecd69_Pt__eq_m), &(p2), &(q))) {
    total = total + 256;
  }
  fc0ecd69_AlwaysEq e1 = {0};
  fc0ecd69_AlwaysEq___init__(&(e1), 3);
  fc0ecd69_AlwaysEq e2 = {0};
  fc0ecd69_AlwaysEq___init_copy__(&(e2), &(e1));
  fc0ecd69_AlwaysEq___assign__(&(e2), &(e1));
  if (fc0ecd69_AlwaysEq___eq__(&(e2), &(e1))) {
    total = total + 512;
  }
  fc0ecd69__dispose_AlwaysEq(&(e2));
  fc0ecd69__dispose_AlwaysEq(&(e1));
  fc0ecd69__dispose_Pt(&(p2));
  fc0ecd69__dispose_Wrap(&(w2));
  fc0ecd69__dispose_Buf(&(buf2));
  fc0ecd69__dispose_Num(&(a2));
  fc0ecd69__dispose_Wrap(&(w));
  fc0ecd69__dispose_Buf(&(buf));
  fc0ecd69__dispose_AlwaysEq(&($tmp$init$1));
  fc0ecd69__dispose_Holder(&(h2));
  fc0ecd69__dispose_AlwaysEq(&($tmp$init$0));
  fc0ecd69__dispose_Holder(&(h1));
  fc0ecd69__dispose_Pt(&(q));
  fc0ecd69__dispose_Pt(&(p));
  fc0ecd69__dispose_Num(&(c));
  fc0ecd69__dispose_Num(&(b));
  fc0ecd69__dispose_Num(&(a));
  return total % 251;
}

static bool fc0ecd69_Pt__eq(fc0ecd69__closure_1 *$env, fc0ecd69_Pt *self, fc0ecd69_Pt *o) {
  (void)$env;
  return self->x == o->x && self->y == o->y;
}

static bool fc0ecd69_Holder__eq(fc0ecd69__closure_2 *$env, fc0ecd69_Holder *self, fc0ecd69_Holder *o) {
  (void)$env;
  return fc0ecd69_AlwaysEq___eq__(&(self->e), &(o->e)) && self->k == o->k;
}

static fc0ecd69_Num fc0ecd69_Num___add__(const fc0ecd69_Num *self, const fc0ecd69_Num *o) {
  fc0ecd69_Num $tmp$init$2 = {0};
  fc0ecd69_Num___init__(&($tmp$init$2), self->v + o->v);
  return $tmp$init$2;
}

static fc0ecd69_Num fc0ecd69_Num___sub__(const fc0ecd69_Num *self, const fc0ecd69_Num *o) {
  fc0ecd69_Num $tmp$init$3 = {0};
  fc0ecd69_Num___init__(&($tmp$init$3), self->v - o->v);
  return $tmp$init$3;
}

static fc0ecd69_Num fc0ecd69_Num___mul__(const fc0ecd69_Num *self, const fc0ecd69_Num *o) {
  fc0ecd69_Num $tmp$init$4 = {0};
  fc0ecd69_Num___init__(&($tmp$init$4), self->v * o->v);
  return $tmp$init$4;
}

static fc0ecd69_Num fc0ecd69_Num___div__(const fc0ecd69_Num *self, const fc0ecd69_Num *o) {
  fc0ecd69_Num $tmp$init$5 = {0};
  fc0ecd69_Num___init__(&($tmp$init$5), self->v / o->v);
  return $tmp$init$5;
}

static fc0ecd69_Num fc0ecd69_Num___mod__(const fc0ecd69_Num *self, const fc0ecd69_Num *o) {
  fc0ecd69_Num $tmp$init$6 = {0};
  fc0ecd69_Num___init__(&($tmp$init$6), self->v % o->v);
  return $tmp$init$6;
}

static fc0ecd69_Num fc0ecd69_Num___and__(const fc0ecd69_Num *self, const fc0ecd69_Num *o) {
  fc0ecd69_Num $tmp$init$7 = {0};
  fc0ecd69_Num___init__(&($tmp$init$7), self->v & o->v);
  return $tmp$init$7;
}

static fc0ecd69_Num fc0ecd69_Num___or__(const fc0ecd69_Num *self, const fc0ecd69_Num *o) {
  fc0ecd69_Num $tmp$init$8 = {0};
  fc0ecd69_Num___init__(&($tmp$init$8), self->v | o->v);
  return $tmp$init$8;
}

static fc0ecd69_Num fc0ecd69_Num___xor__(const fc0ecd69_Num *self, const fc0ecd69_Num *o) {
  fc0ecd69_Num $tmp$init$9 = {0};
  fc0ecd69_Num___init__(&($tmp$init$9), self->v ^ o->v);
  return $tmp$init$9;
}

static fc0ecd69_Num fc0ecd69_Num___shl__(const fc0ecd69_Num *self, const fc0ecd69_Num *o) {
  fc0ecd69_Num $tmp$init$10 = {0};
  fc0ecd69_Num___init__(&($tmp$init$10), self->v << o->v);
  return $tmp$init$10;
}

static fc0ecd69_Num fc0ecd69_Num___shr__(const fc0ecd69_Num *self, const fc0ecd69_Num *o) {
  fc0ecd69_Num $tmp$init$11 = {0};
  fc0ecd69_Num___init__(&($tmp$init$11), self->v >> o->v);
  return $tmp$init$11;
}

static fc0ecd69_Num fc0ecd69_Num___neg__(const fc0ecd69_Num *self) {
  fc0ecd69_Num $tmp$init$12 = {0};
  fc0ecd69_Num___init__(&($tmp$init$12), -self->v);
  return $tmp$init$12;
}

static fc0ecd69_Num fc0ecd69_Num___bnot__(const fc0ecd69_Num *self) {
  fc0ecd69_Num $tmp$init$13 = {0};
  fc0ecd69_Num___init__(&($tmp$init$13), ~self->v);
  return $tmp$init$13;
}

static bool fc0ecd69_Num___not__(const fc0ecd69_Num *self) {
  return self->v == 0;
}

static bool fc0ecd69_Num___eq__(const fc0ecd69_Num *self, const fc0ecd69_Num *o) {
  return self->v == o->v;
}

static bool fc0ecd69_Num___lt__(const fc0ecd69_Num *self, const fc0ecd69_Num *o) {
  return self->v < o->v;
}

static bool fc0ecd69_Num___le__(const fc0ecd69_Num *self, const fc0ecd69_Num *o) {
  return self->v <= o->v;
}

static bool fc0ecd69_Num___gt__(const fc0ecd69_Num *self, const fc0ecd69_Num *o) {
  return self->v > o->v;
}

static bool fc0ecd69_Num___ge__(const fc0ecd69_Num *self, const fc0ecd69_Num *o) {
  return self->v >= o->v;
}

static int32_t fc0ecd69_Num_twice(int32_t x) {
  return x * 2;
}

static void fc0ecd69_Num___init__(fc0ecd69_Num *self, int32_t v) {
  self->v = v;
}

static void fc0ecd69_Num___init_copy__(fc0ecd69_Num *self, fc0ecd69_Num *o) {
  self->v = o->v;
}

static void fc0ecd69_Num___assign__(fc0ecd69_Num *self, fc0ecd69_Num *o) {
  self->v = o->v;
}

static void fc0ecd69_Num___dispose__(fc0ecd69_Num *self) {
  (void)self;
}

static size_t fc0ecd69_Buf___len__(const fc0ecd69_Buf *self) {
  return (self->items).len;
}

static int32_t *fc0ecd69_Buf___index__(fc0ecd69_Buf *self, int32_t i) {
  return &((self->items).ptr[cluxrt_check_index((self->items).len, (size_t)(i))]);
}

static clux_slice_i32 fc0ecd69_Buf___slice__(fc0ecd69_Buf *self, size_t lo, size_t hi) {
  return (clux_slice_i32){ (self->items).ptr + lo, (size_t)(hi - lo) };
}

static void fc0ecd69_Buf___init__(fc0ecd69_Buf *self, clux_slice_i32 items) {
  self->items = items;
}

static void fc0ecd69_Buf___init_copy__(fc0ecd69_Buf *self, fc0ecd69_Buf *o) {
  self->items = o->items;
}

static void fc0ecd69_Buf___assign__(fc0ecd69_Buf *self, fc0ecd69_Buf *o) {
  self->items = o->items;
}

static void fc0ecd69_Buf___dispose__(fc0ecd69_Buf *self) {
  (void)self;
}

static fc0ecd69_Inner *fc0ecd69_Wrap___deref__(const fc0ecd69_Wrap *self) {
  return self->inner;
}

static void fc0ecd69_Wrap___init__(fc0ecd69_Wrap *self, fc0ecd69_Inner *inner) {
  self->inner = inner;
}

static void fc0ecd69_Wrap___init_copy__(fc0ecd69_Wrap *self, fc0ecd69_Wrap *o) {
  self->inner = o->inner;
}

static void fc0ecd69_Wrap___assign__(fc0ecd69_Wrap *self, fc0ecd69_Wrap *o) {
  self->inner = o->inner;
}

static void fc0ecd69_Wrap___dispose__(fc0ecd69_Wrap *self) {
  (void)self;
}

static void fc0ecd69_Pt___init__(fc0ecd69_Pt *self, int32_t x, int32_t y) {
  self->x = x;
  self->y = y;
}

static void fc0ecd69_Pt___init_copy__(fc0ecd69_Pt *self, fc0ecd69_Pt *o) {
  self->x = o->x;
  self->y = o->y;
}

static void fc0ecd69_Pt___assign__(fc0ecd69_Pt *self, fc0ecd69_Pt *o) {
  self->x = o->x;
  self->y = o->y;
}

static void fc0ecd69_Pt___dispose__(fc0ecd69_Pt *self) {
  (void)self;
}

static bool fc0ecd69_AlwaysEq___eq__(const fc0ecd69_AlwaysEq *self, const fc0ecd69_AlwaysEq *o) {
  (void)self;
  (void)o;
  return true;
}

static void fc0ecd69_AlwaysEq___init__(fc0ecd69_AlwaysEq *self, int32_t v) {
  self->v = v;
}

static void fc0ecd69_AlwaysEq___init_copy__(fc0ecd69_AlwaysEq *self, fc0ecd69_AlwaysEq *o) {
  self->v = o->v;
}

static void fc0ecd69_AlwaysEq___assign__(fc0ecd69_AlwaysEq *self, fc0ecd69_AlwaysEq *o) {
  self->v = o->v;
}

static void fc0ecd69_AlwaysEq___dispose__(fc0ecd69_AlwaysEq *self) {
  (void)self;
}

static void fc0ecd69__dispose_Num(fc0ecd69_Num *self) {
  fc0ecd69_Num___dispose__(self);
}

static void fc0ecd69__dispose_Pt(fc0ecd69_Pt *self) {
  fc0ecd69_Pt___dispose__(self);
}

static void fc0ecd69__dispose_AlwaysEq(fc0ecd69_AlwaysEq *self) {
  fc0ecd69_AlwaysEq___dispose__(self);
}

static void fc0ecd69__dispose_Holder(fc0ecd69_Holder *self) {
  fc0ecd69__dispose_AlwaysEq(&(self->e));
}

static void fc0ecd69__dispose_Buf(fc0ecd69_Buf *self) {
  fc0ecd69_Buf___dispose__(self);
}

static void fc0ecd69__dispose_Wrap(fc0ecd69_Wrap *self) {
  fc0ecd69_Wrap___dispose__(self);
}

int32_t cluxrt_entry(int32_t argc, const char *const *argv) {
  clux_slice_str args = {(const char **)argv, (size_t)argc};
  return fc0ecd69_main(args);
}
