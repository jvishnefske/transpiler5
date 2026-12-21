// RUN: split-file %s %t
// RUN: emitrust-import-c %t/local.c | FileCheck %S/Inputs/string-fn-member-region.c.checks --check-prefix=LOCAL
// RUN: emitrust-import-c %t/decomposed.c | FileCheck %S/Inputs/string-fn-member-region.c.checks --check-prefix=DECOMP

// FR-87: hosted byte-family <string.h> calls (memset/memcpy/memmove/
// memcmp) accept MEMBER-ARRAY regions — the shapes FR-74/86 already
// admit as slice ARGUMENTS now also resolve as memset/memcpy REGIONS.
// The region argument reuses the member-array interception exactly
// (`emitrust.member` chain over the root place -> `emitrust.slice_of`
// at the cursor), then the FR-72 element rules pick the helper image
// (i8 -> the historical helpers, ui8 -> the `_u8` family), so the
// emitted helper signature always agrees with the call site. Pinned:
// the DOT root, the ARROW root, a NESTED dot chain, the OFFSET cursor
// forms (`&c->V[k]` runtime-pure and constant), the DECOMPOSED
// (null-compared struct pointer, tinycrypt's ctr_prng uninstantiate)
// root, memcmp in VALUE position, and — the u32 subset — a `unsigned
// int` member array as a memset DESTINATION: memset semantics are
// bytes, and when the byte count is a compile-time constant multiple
// of 4 and the fill byte is a compile-time constant, the word fill
// `b * 0x01010101` is byte-exact (endianness-neutral: all four bytes
// equal), lowered through the new `__emitrust_memset_u32` image.
// SAME-(root, field-path) memcpy/memmove take ONE mutable borrow of
// the member plus both cursors through `copy_within` (memmove's
// overlap-correct semantics, refining C's undefined overlapping
// memcpy) — the naive two-borrow form is rustc E0502; DISJOINT sibling
// fields of one struct keep the legal two-borrow form. memcmp borrows
// shared, so even the same field twice is admitted.

//--- local.c
#include <string.h>

struct K {
  unsigned int words[8];
};
struct C {
  unsigned char V[16];
  unsigned char W[16];
  struct K key;
  unsigned int n;
};
struct T {
  char name[8];
  unsigned int n;
};
struct Inner {
  unsigned char iv[8];
  unsigned int t;
};
struct Outer {
  struct Inner in;
  unsigned int n;
};

static void touch(struct C *c, unsigned int k) {
  /* ARROW root: memset over the whole ui8 member array. */
  memset(c->V, 0xff, sizeof c->V);
  /* OFFSET cursor, runtime PURE index (a parameter read): the FR-86
     cursor form as a REGION — member place at the cast-to-i64 index. */
  memset(&c->V[k], 0xAB, 4);
  /* u32 NESTED member array as memset destination, zero fill, sizeof
     count — the ctr_prng shape: word image, byte count stays i64. */
  memset(c->key.words, 0x00, sizeof c->key.words);
  /* u32 NONZERO fill: the word MUST be the replicated byte
     0xAB * 0x01010101 = 0xABABABAB (a hand-picked word is exactly the
     miscompile the spike's byte-diff caught). Partial count 8 fills
     two words. */
  memset(c->key.words, 0xAB, 8);
  /* SAME (root, field-path) memcpy: one mutable member borrow, both
     cursors, `copy_within` (u8 image — the region is ui8). */
  memcpy(c->V, c->V + 8, 8);
  /* DISJOINT sibling fields: the legal two-borrow form (mut dst,
     shared src), u8 helper. Both member places resolve at argument
     time; the two borrows are created back to back before the call. */
  memcpy(c->W, c->V, sizeof c->W);
  /* Overlapping same-field memmove: the same copy_within lowering is
     exactly memmove's semantics; dst cursor is the runtime index. */
  memmove(&c->W[k], c->W, 8);
}

int main(void) {
  struct C c;
  struct T t;
  struct Outer o;
  /* DOT root over the local struct. */
  memset(c.V, 0, sizeof c.V);
  /* An i8 (char) member array keeps the historical i8 helper: the u8
     image is selected by the region element, never blanket-applied. */
  memset(t.name, 'x', 3);
  /* NESTED dot chain: two member projections, then the slice. */
  memset(o.in.iv, 1, sizeof o.in.iv);
  t.n = 0u;
  o.n = 0u;
  c.n = 0u;
  touch(&c, 2u);
  /* memcmp in VALUE position: both borrows shared, sibling fields. */
  return memcmp(c.V, c.W, 8) & 1;
}

// Every requested helper image is emitted exactly once, as safe Rust;
// the u32 fill image walks words but compares BYTE count.

//--- decomposed.c

/* Library TU (no main, external linkage): the null-compared context
   pointer demotes to the FR-86 DECOMPOSED slice-of-struct
   representation — tinycrypt ctr_prng's tc_ctr_prng_uninstantiate,
   verbatim: the u32 nested `ctx->key.words` memset (line 275) and the
   byte `ctx->V` memset (line 276), both with sizeof counts. */

#include <string.h>

struct K {
  unsigned int words[44];
};
struct P {
  struct K key;
  unsigned char V[16];
  unsigned int reseedCount;
};

void uninst(struct P *ctx) {
  if (0 != ctx) {
    /* subscript-at-cursor -> member -> member -> mut u32 slice ->
       word-fill image; sizeof count 44*4 = 176 stays the byte count. */
    memset(ctx->key.words, 0x00, sizeof ctx->key.words);
    /* The byte member of the same decomposed root: u8 image. */
    memset(ctx->V, 0x00, sizeof ctx->V);
    ctx->reseedCount = 0u;
  }
}
