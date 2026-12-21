// RUN: emitrust-import-c %s | FileCheck %S/Inputs/member-array-arg.c.checks

// FR-74: a member-array call argument (`bump(s.iv, s.n)` — tinycrypt's
// compress shape) decays to the SAME slice-parameter convention a
// top-level array argument uses: the argument lowers to an
// `emitrust.slice_of` over the member PLACE (`emitrust.member`) at
// cursor 0, and the callee's pointer parameter classifies as a slice
// reference through the ordinary Phase-1b fallback (member arrays can
// never owner-promote — promotion requires a plain local-array storage
// base — so the slice path is the only lowering and this pin keeps it
// honest). Pinned shapes: a byte (ui8) and a NON-byte (i32) element
// member array, the shared/const form, a NESTED dot chain, an ARROW
// base through a struct-pointer parameter, and the
// disjoint-sibling-fields shape — two member arrays of ONE struct into
// two mutable slice parameters in one call, which is provably
// non-overlapping in C and renders as a legal two-simultaneous-&mut
// borrow in Rust. Note main deliberately touches no member array
// element before the pinned calls, so each pinned `member` op is the
// argument's own projection.
//
// FR-86 extends the SAME interception with a NONZERO cursor for the
// OFFSET spellings `s.m + k` and `&s.m[k]` (tinycrypt's
// `add_round_key(state, s->words + Nb*Nr)` and hmac's
// `&dummy_state.key[TC_SHA256_DIGEST_SIZE]`): `slice_of` already takes
// a cursor operand, so the offset argument is the member place at
// cursor k. An integer-constant index folds to a literal i64 cursor; a
// runtime index is admitted only when conservatively PURE (it is
// evaluated exactly once, ahead of the call) and rides in as the
// cast-to-i64 rvalue. Both dot and arrow roots are pinned, in the
// constant and the runtime-pure form — these were FR-74's explicitly
// deferred frontier arms (OFFSETPLUS/OFFSETSUB), now moved forward.

struct S {
  unsigned char a[8];
  unsigned char b[8];
  int k[8];
  unsigned int n;
};

/* Mutable byte-slice callee: Phase-1b slice classification. */
static void bump(unsigned char *buf, unsigned len) {
  unsigned i;
  for (i = 0; i < len; i++)
    buf[i] = (unsigned char)(buf[i] + 1u);
}

/* TWO mutable byte-slice parameters, fed by SIBLING fields below. */
static void mix(unsigned char *x, unsigned char *y, unsigned len) {
  unsigned i;
  for (i = 0; i < len; i++) {
    x[i] = (unsigned char)(x[i] + y[i]);
    y[i] = (unsigned char)(y[i] ^ x[i]);
  }
}

/* Shared (const) byte-slice callee. */
static unsigned csum(const unsigned char *p, unsigned len) {
  unsigned i, s = 0;
  for (i = 0; i < len; i++)
    s += p[i];
  return s;
}

/* NON-byte element type: the member array's i32 element must agree. */
static int isum(int *v, unsigned len) {
  v[0] = v[(int)len - 1] + 3;
  return v[0];
}

/* ARROW base: the struct-pointer parameter's member array decays the
   same way — slice_of over the deref'd member place at cursor 0. */
static void compress(struct S *s) {
  bump(s->a, s->n);
  /* Disjoint SIBLING fields of one struct in ONE call: admitted. */
  mix(s->a, s->b, s->n);
  /* FR-86 ARROW-root offset, CONSTANT index: the `+ 4` folds to a
     literal i64 cursor on the same member place. */
  bump(s->a + 4, 4u);
  /* FR-86 ARROW-root offset, RUNTIME PURE index (`&s->b[s->n - 6u]`):
     the index expression is a member load — pure, evaluated once —
     and becomes the cast-to-i64 cursor. */
  bump(&s->b[s->n - 6u], 2u);
}

/* NESTED dot chain: o.in.iv projects two members deep (the C field
   `in` renders as the raw-identifier-avoiding `in_`). */
struct Inner {
  unsigned char iv[8];
  unsigned int t;
};
struct Outer {
  struct Inner in;
  unsigned int n;
};

int main(void) {
  /* Designated initializers zero-fill every array the callees read. */
  struct S s = {.n = 8u};
  struct Outer o = {.in = {.t = 1u}, .n = 8u};
  /* Dot base over the local struct at cursor 0. */
  bump(s.a, s.n);
  /* Shared borrow of the member place for the const parameter. */
  unsigned c = csum(s.a, s.n);
  /* Non-byte element member array. */
  int r = isum(s.k, 8u);
  /* Nested dot chain: two member projections, then the slice. */
  bump(o.in.iv, o.n);
  /* FR-86 DOT-root offset, CONSTANT index — the former OFFSETPLUS
     frontier arm (`s.a + 2`), now a positive pin. */
  bump(s.a + 2, 6u);
  /* FR-86 DOT-root subscript-address, RUNTIME PURE index — the former
     OFFSETSUB arm's spelling with a member-load index (`&s.a[s.n - 4u]`,
     the hmac/cmac shape), shared borrow for the const parameter. */
  c += csum(&s.a[s.n - 4u], 4u);
  compress(&s);
  return (int)(c & 3u) + (r & 3);
}
