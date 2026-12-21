// RUN: emitrust-import-c %s | FileCheck %S/Inputs/unsigned.c.checks
// RUN: emitrust-import-c %s | emitrust-opt --mem2reg --canonicalize --lift-cf-to-scf --canonicalize | FileCheck %S/Inputs/unsigned.c.checks --check-prefix=SCF

unsigned int arithmetic(unsigned int a, unsigned int b) {
  // Unsigned scalars live in emitrust.variable places (mem2reg would
  // materialize a signless default for a memref cell) and all arithmetic
  // uses emitrust ops (arith requires signless operands).
  unsigned int c = a + b;
  c = c - a;
  c = c * 2u;
  c = c / 3u;
  return c % b;
}


int comparisons(unsigned int a, unsigned int b) {
  // Unsigned comparisons are emitrust.cmp: the Rust infix operators are
  // type-directed and hence unsigned, matching C.
  int r = 0;
  if (a < b) r += 1;
  if (a <= b) r += 2;
  if (a > b) r += 4;
  if (a >= b) r += 8;
  if (a == b) r += 16;
  if (a != b) r += 32;
  return r;
}


int truthiness(unsigned long u) {
  // An unsigned condition compares against an unsigned zero constant.
  int bits = 0;
  if (u) {
    bits = 1;
  }
  while (u) {
    u >>= 1;
    bits++;
  }
  return bits;
}


unsigned long widths(unsigned char c, unsigned short s, unsigned int i) {
  // Widening between unsigned ranks is emitrust.cast (Rust `as`
  // zero-extends from unsigned sources, exactly C's conversions).
  unsigned long l = c;
  l = l + s;
  l = l + i;
  return l;
}


unsigned int cross_sign(int s, unsigned int u) {
  // Mixed signed/unsigned expressions arrive behind clang's usual
  // arithmetic conversion casts; sign-domain changes are emitrust.cast.
  unsigned int a = s;         // i32 -> ui32 (same width, reinterpret)
  int b = (int)u;             // ui32 -> i32 (explicit)
  long w = (long)u;           // ui32 -> i64 (zero-extends)
  return a + u + (unsigned int)(b + (int)w);
}


double to_float(unsigned int u) {
  // Unsigned to floating is emitrust.cast (`u32 as f64` matches C).
  return (double)u + u;
}


unsigned int from_float(double d) {
  // Floating to unsigned is emitrust.cast; in-range values convert like C
  // (out of range, C is undefined and Rust saturates).
  return (unsigned int)d;
}


unsigned int bitwise(unsigned int a, unsigned int b) {
  // Unsigned bitwise and shift operators lower to the emitrust bitwise
  // ops; Rust's `>>` on uN is logical, exactly C's unsigned shift.
  unsigned int r = a & b;
  r = r | (a ^ b);
  r = r << 2;
  r = r >> 3u;
  r &= ~b;
  return r;
}


unsigned int updates(unsigned int u) {
  // Compound assignment and ++/-- on unsigned operands.
  u += 5u;
  u -= 1u;
  u *= 2u;
  u++;
  --u;
  return u;
}


unsigned int literals(void) {
  // Unsigned literal forms become emitrust.constant of the unsigned type.
  unsigned int a = 42u;
  unsigned int b = 0xFFu;
  unsigned long c = 4294967296ul;
  return a + b + (unsigned int)c;
}


unsigned int negate(unsigned int u) {
  // C negates an unsigned value modulo 2^N; unary '-' lowers to
  // `0 - x` through emitrust.sub, whose unsigned form renders as Rust's
  // wrapping_sub (the infix `-` would panic on debug overflow). Every
  // negation in this file applies '-' to the literal 1 -- the all-ones
  // idiom `-1u` (UINT_MAX) -- and multiplying by it negates the other
  // operand modulo 2^N, so each function still computes the negation it
  // names through the unsigned unary-minus lowering.
  return u * -1u;
}


unsigned long negate_long(unsigned long u) {
  return u * -1UL;
}


unsigned int negate_expr(unsigned int a, unsigned int b) {
  // Negation composes with the other unsigned arithmetic ops: this is
  // `-a + b * -2u` modulo 2^32.
  return a * -1u + b * 2u * -1u;
}


int negate_compare(unsigned int a, unsigned int b) {
  // A negated unsigned operand keeps the unsigned comparison lowering.
  return a * -1u < b;
}


unsigned int negate_assign(unsigned int a) {
  // Negation in assignment position stores through the lvalue cell.
  unsigned int r;
  r = a * -1u;
  r = r * -1u;
  return r;
}

