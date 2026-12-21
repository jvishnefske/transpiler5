// RUN: split-file %s %t
// RUN: emitrust-import-c %t/local.c | FileCheck %S/Inputs/memset-typed-splat.c.checks --check-prefix=LOCAL
// RUN: emitrust-import-c %t/member.c | FileCheck %S/Inputs/memset-typed-splat.c.checks --check-prefix=MEMBER
// RUN: emitrust-import-c %t/indexing.c | FileCheck %S/Inputs/memset-typed-splat.c.checks --check-prefix=INDEX

// FR-97: byte-splat memset over TYPED integer arrays — the
// generalization of FR-87's gated u32 member subset to every mapped
// width (i16/u16/i32/u32/i64/u64) and, new, to LOCAL typed arrays as
// destinations (FR-87 admitted member regions only; a local
// `int16_t last[256]` — heatshrink_encoder's do_indexing — died on the
// char-array rejection). memset semantics are bytes, so the fill is
// byte-exact exactly when the byte count provably covers whole
// elements (compile-time constant, multiple of the element size) and
// the fill byte is a compile-time constant: the fill WORD is then the
// byte replicated per width (b * 0x0101 / 0x01010101 /
// 0x0101010101010101, endianness-neutral because all bytes are equal).
// Pinned: the REPLICATION CONSTANTS for the non-symmetric byte 0xAB
// (0xABAB = -21589i16 / 43947u16, 0xABABABAB = -1414812757i32,
// 0xABAB..AB = -6076574518398440533i64) and for 0xFF (-1i16, u64's
// exact all-ones 18446744073709551615) — a hand-picked word constant
// is exactly the miscompile FR-87's byte-diff caught; the sizeof(a)
// count spelling (a C integer constant expression, folded by
// getIntegerConstantExpr — no new folding); LOCAL i16/u16/i32/u32/
// i64/u64 destinations; MEMBER i16/u16 destinations (arrow and dot
// roots) through the FR-74/86 interception; and the per-width
// `__emitrust_memset_*` helper images, whose `n` stays the BYTE count
// while the walker strides the element size.

//--- local.c
#include <string.h>
#include <stdint.h>

int main(void) {
  int16_t a[8];
  uint16_t b[8];
  int32_t q[4];
  unsigned int w[8];
  int64_t r[3];
  uint64_t u[2];
  /* i16 local, 0xFF fill, sizeof count: fill word 0xFFFF = -1i16. */
  memset(a, 0xFF, sizeof(a));
  /* i16 local, 0xAB (the non-symmetric proof byte): 0xABAB = -21589. */
  memset(a, 0xAB, sizeof(a));
  /* i16 local, zero fill, PARTIAL count 4 (two elements). */
  memset(a, 0x00, 4);
  /* u16 local: the unsigned image, 0xABAB = 43947u16. */
  memset(b, 0xAB, sizeof(b));
  /* i32 local: 0xABABABAB = -1414812757i32. */
  memset(q, 0xAB, sizeof(q));
  /* Local u32 array: FR-87's image now reachable from a local
     destination. */
  memset(w, 0xAB, sizeof(w));
  /* i64 local: 0xABAB..AB = -6076574518398440533i64. */
  memset(r, 0xAB, sizeof(r));
  /* u64 local, 0xFF: the EXACT all-ones bit pattern (u64::MAX). */
  memset(u, 0xFF, sizeof(u));
  return (int)(a[0] & 1) + (int)(b[0] & 1u) + (q[0] & 1) +
         (int)(w[0] & 1u) + (int)(r[0] & 1) + (int)(u[0] & 1u);
}

// Every requested per-width helper image is emitted exactly once, as
// safe Rust, in kStringHelpers table order; `n` stays the BYTE count.

//--- member.c
#include <string.h>
#include <stdint.h>

struct S {
  int16_t last[256];
  uint16_t w[4];
  unsigned int n;
};

void touch(struct S *s) {
  /* ARROW root: i16 member array, 0xFF, sizeof count — the FR-74/86
     member interception feeds the same gated fill image as a local. */
  memset(s->last, 0xFF, sizeof(s->last));
  /* ARROW root: u16 member, 0xFF = 65535u16. */
  memset(s->w, 0xFF, sizeof(s->w));
}

int main(void) {
  struct S s;
  /* DOT root over the local struct: 0xAB, partial count 8 (four
     elements of the 256). */
  memset(s.last, 0xAB, 8);
  s.n = 0u;
  touch(&s);
  return (int)(s.last[0] & 1);
}

//--- indexing.c
#include <string.h>
#include <stdint.h>

/* heatshrink_encoder.c do_indexing, minimized (FR-96's residual
   micro-front): a LOCAL `int16_t last[256]` memset to 0xFF and read
   back through typed indexing. Library TU (no main). */
int16_t probe(void) {
  int16_t last[256];
  memset(last, 0xFF, sizeof(last));
  last[3] = 7;
  return last[3];
}
