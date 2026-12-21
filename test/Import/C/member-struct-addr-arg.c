// RUN: split-file %s %t
// RUN: emitrust-import-c %t/slice-rep.c | FileCheck %S/Inputs/member-struct-addr-arg.c.checks --check-prefix=SLICE
// RUN: emitrust-import-c %t/owner-rep.c | FileCheck %S/Inputs/member-struct-addr-arg.c.checks --check-prefix=OWNER
// RUN: emitrust-import-c --externals-trait %t/shared-req.c %t/empty.c \
// RUN:   | FileCheck %S/Inputs/member-struct-addr-arg.c.checks --check-prefix=SHARED

// FR-90: a member-ADDRESS argument (`&s->field`, field STRUCT-typed) to
// a struct-pointer parameter, through a NULL-COMPARED — and therefore
// DECOMPOSED — struct-pointer root. This is the struct-typed sibling of
// FR-74/86's member-ARRAY arguments and the exact residual behind every
// remaining "unsupported pointer target expression" corpus site (7
// sites, all tinycrypt: ctr_prng's `tc_aes_encrypt(..., &ctx->key)` x3,
// hmac's `tc_sha256_init(&ctx->hash_state)` x3, hmac_prng's
// `tc_hmac_init(&prng->h)` at :210). The FR-90 spike REFUTED the "loop
// context breaks it" framing: `&s->field` through a NON-null-checked
// ref/mut_ref param already borrows via emitLValue, in and out of
// loops; the trigger is the null compare, which demotes the root to the
// (slice-of-struct base, i64 cursor) decomposition where
// classifyMemberAddress has no arrow-root representation. The admitted
// lowering builds the member place exactly the way FR-86 mechanism A
// already does for member arrays — subscript the region base at the
// CURRENT cursor, then project the field chain — and borrows THAT place
// at the parameter's own mutability. Pinned per decomposed
// representation (the Phase-1b SLICE form a multi-base caller produces
// — the corpus's --incremental shape — and the OWNER-method form): the
// straight-line mutable borrow, the SAME shape inside a while loop
// (hmac_prng 210 — a fresh borrow per iteration, nothing loop-specific),
// the disjoint-sibling double borrow (`two(&s->h, &s->g)` — two struct
// fields of ONE decomposed root in one call, rustc-verified legal in the
// FR-90 spike), the MIXED addr_of + slice_of pair over one root
// (`mixed(&s->h, s->key, ...)` — the real hmac_prng generate() shape,
// admitted by the (root, field-path) guard's disjoint-prefix compare),
// a NESTED dot link under the arrow root (`&s->d.l` — the field-path
// machinery admits it trivially), and the const-POINTEE spellings of
// BOTH borrow shapes: a DEFINED `const struct Inner *` parameter keeps
// the historical `&mut T` convention (FR-55 leaves non-u8 const
// pointees mutable; the argument's qualification NoOp is peeled inside
// the interception only, so the borrow is mut), while the FR-80
// requirement convention — a body-less const-struct-pointee declaration
// under --externals-trait — is the ONE C spelling that yields a true
// SHARED `!emitrust.ref<struct>` parameter, and the member address then
// borrows SHARED through the same decomposed place (its own SHARED
// prefix below). The folded-to-false null compare is pinned so the
// demotion context stays visible.

//--- slice-rep.c

/* Library TU (no main, external linkage): the null-compared parameter
   classifies as a slice-of-struct region — the corpus's shape. */

struct Inner {
  unsigned int a;
  unsigned int b;
};
struct Deep {
  struct Inner l;
  unsigned int t;
};
struct C {
  struct Inner h;
  struct Inner g;
  struct Deep d;
  unsigned char key[8];
  unsigned int n;
};

/* Mutable struct-pointer callee (no null check of its own, so it keeps
   the mut_ref receiver convention — tinycrypt's cross-TU decl shape). */
void bump(struct Inner *x, unsigned int d) {
  x->a += d;
  x->b ^= x->a;
}

/* A DEFINED const-pointee callee: FR-55 keeps non-u8 const pointees on
   the historical mut_ref convention, so the borrow below is mut and the
   argument's qualification NoOp is peeled by the interception. */
unsigned int fold(const struct Inner *x) {
  return x->a * 3u + x->b;
}

/* Two mutable struct-pointer parameters: the disjoint-sibling target. */
void two(struct Inner *x, struct Inner *y) {
  x->a += y->b;
  y->b ^= x->a;
}

/* Mutable struct borrow + shared byte slice: the mixed-pair target. */
void mixed(struct Inner *x, const unsigned char *k, unsigned int len) {
  unsigned int i;
  for (i = 0u; i < len; i++)
    x->b += (unsigned int)k[i] * (i + 1u);
}

void update(struct C *s) {
  /* The null compare folds to a constant false discriminant. */
  if (s == (struct C *)0)
    return;
  /* Straight-line mutable member-address borrow through the decomposed
     root: subscript-at-cursor -> member -> addr_of mut. */
  bump(&s->h, 3u);
  /* The SAME shape inside a while loop (hmac_prng.c:210): a fresh
     borrow per iteration, nothing loop-specific — the loop is still CFG
     form (`cf.cond_br`) at import time. */
  while (s->n < 4u) {
    bump(&s->h, s->n);
    s->n = s->n + 1u;
  }
  /* Disjoint sibling fields of ONE decomposed root in one call. */
  two(&s->h, &s->g);
  /* MIXED pair over one root: addr_of of one field, slice_of of a
     sibling member array — the hmac_prng generate() shape. */
  mixed(&s->h, s->key, 8u);
  /* NESTED dot link under the arrow root: path [d, l]. */
  bump(&s->d.l, 1u);
  /* Const-POINTEE defined callee: the qualification NoOp is peeled and
     the borrow stays MUT (the parameter's own convention). */
  s->n = fold(&s->h) & 7u;
}

//--- owner-rep.c

/* A single local struct-array driver OWNER-promotes: `update` becomes a
   method whose region base is the receiver's data member — the other
   spelling of the same decomposed (base place + cursor) model. */

struct Inner {
  unsigned int a;
  unsigned int b;
};
struct C {
  struct Inner h;
  struct Inner g;
  unsigned int n;
};

static void bump(struct Inner *x, unsigned int d) {
  x->a += d;
  x->b ^= x->a;
}

static unsigned int fold(const struct Inner *x) {
  return x->a * 3u + x->b;
}

static void update(struct C *s) {
  if (s == (struct C *)0)
    return;
  /* Same borrow lowering over the owner's data array place. */
  bump(&s->h, 3u);
  /* Disjoint sibling in the same statement list (fresh borrow; the
     value argument reads s->h.a through its own member chain first). */
  bump(&s->g, s->h.a & 7u);
  /* Const-POINTEE defined callee through the owner data place: the
     qualification NoOp is peeled, the borrow stays MUT. */
  s->n = s->n + (fold(&s->h) & 7u);
}

int main(void) {
  struct C arr[1];
  arr[0].h.a = 1u;
  arr[0].h.b = 2u;
  arr[0].g.a = 3u;
  arr[0].g.b = 4u;
  arr[0].n = 0u;
  update(arr);
  update(arr);
  return (int)(arr[0].n & 1u);
}

//--- shared-req.c

/* FR-80 requirement convention: a body-less const-struct-pointee
   declaration under --externals-trait maps to a true SHARED
   `!emitrust.ref<struct>` requirement parameter — the one C spelling of
   a shared struct borrow — and the member address of the decomposed
   root borrows SHARED through the same subscript-at-cursor place. */

struct Inner {
  unsigned int a;
  unsigned int b;
};
struct Outer {
  struct Inner h;
  unsigned int n;
};

unsigned int fold(const struct Inner *x);

unsigned int drive(struct Outer *o) {
  if (o == (struct Outer *)0)
    return 1u;
  return fold(&o->h);
}

//--- empty.c
/* Second TU: --externals-trait requirement promotion is a project-level
   decision (the merged module must not define main). */
