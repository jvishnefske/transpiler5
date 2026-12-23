// REQUIRES: cargo
// FR-229 Wave 1, capability A: the SCALAR byte view. `(unsigned char *)&x`
// at a byte-slice argument is the object representation of `x`, which the
// typed model never materializes; it lowers as `T::to_ne_bytes(x)` into a
// synthetic `[u8; sizeof(T)]` local that the callee then borrows. The
// invariant pinned here is that those bytes are the TARGET's bytes: the
// program prints them as hex, so a wrong width, a wrong endianness, or a
// wrong signedness mapping (`i32` vs `u32` in the ne_bytes callee name is
// harmless, but `i32` vs `i64` is not) shows up as a stdout difference
// against the clang-built native and NOT as a build failure. `cargo build`
// is compile-only and cannot see any of those.
//
// Every seed is derived from `argc` so no constant fold can pre-compute the
// byte string on either side, and the viewed objects cover both a
// PARAMETER (`driver`'s `x`, the corpus 034 shape) and a local. Widths
// 1/2/4/8 and both signednesses are covered (width 1 as `signed char`, whose
// view through `unsigned char *` is a real reinterpretation), plus the const (`&[u8]`)
// borrow shape beside the mutable (`&mut [u8]`) one. The program is
// deterministic and has no UB: every viewed object is fully initialized
// before the view is taken, and the callees only read.
//
// The subject is print_hex's MUTABLE byte view (`&mut [u8]`) beside print_hex_const's shared one. Static analysis asks for that
// parameter to point to const (c:S995), so this file is the program's
// Sonar-clean TWIN, where it does, and emitrust-ast-probe's `mutable-print-hex`
// mutation drops the pointee's const in the parsed clang AST (the
// declaration, every use, the function type, and the qualification
// conversion Sema put on each caller's argument). The changed unit goes
// through emitrust-cc's own import, lowering, actor lift and crate
// rendering (tools/emitrust-ast-probe/EndToEnd.cpp); the native is clang's
// build of the changed unit printed back as C, whose argc == 1 stdout is
// also recorded in Inputs/byte-view-scalar.expected (scripts/ast-mutation-expected.py).
// PARITY shows the probe's path prints, for the unchanged twin, what
// `emitrust-cc --emit=rust` prints; REPARSE shows the changed unit is the
// tree clang builds from its C; ORIGINAL pins the changed signature.
// RUN: emitrust-cc --emit=rust %s -o %t.twin-cc.rs
// RUN: emitrust-ast-probe --twin --emit=rust mutable-print-hex %s > %t.twin-probe.rs
// RUN: diff %t.twin-cc.rs %t.twin-probe.rs
// RUN: emitrust-ast-probe --emit=check mutable-print-hex %s | FileCheck %s --check-prefix=REPARSE
// REPARSE: shape: match
// RUN: emitrust-ast-probe --emit=c mutable-print-hex %s | FileCheck %s --check-prefix=ORIGINAL
// ORIGINAL: static void print_hex(unsigned char *p, int len) {
// RUN: emitrust-ast-probe --emit=crate -o %t.crate --crate-name byte_view_scalar mutable-print-hex %s
// RUN: cargo build --release --offline --manifest-path %t.crate/Cargo.toml
// RUN: emitrust-ast-probe --emit=c mutable-print-hex %s > %t.orig.c
// RUN: clang -std=c11 %t.orig.c -o %t.native
// RUN: %t.native > %t.native.out
// RUN: %t.crate/target/release/byte_view_scalar > %t.rust.out
// RUN: diff %t.native.out %t.rust.out
// RUN: diff %S/Inputs/byte-view-scalar.expected %t.native.out

int printf(const char *, ...);

static void print_hex(const unsigned char *p, int len) {
  for (int i = 0; i < len; i++)
    printf("%02x", p[i]);
  printf("\n");
}

static void print_hex_const(const unsigned char *p, int len) {
  for (int i = 0; i < len; i++)
    printf("[%02x]", p[i]);
  printf("\n");
}

// The corpus 034 shape verbatim: the viewed object is the by-value
// parameter itself.
static void driver(int x) {
  print_hex((unsigned char *)&x, sizeof(x));
}

int main(int argc, char **argv) {
  int seed = argc;
  int i32v = 0x01020304 * seed + 5;
  unsigned int u32v = 0xdeadbeefu - (unsigned int)seed;
  long long i64v = -1234605616436508552LL + seed;
  unsigned short u16v = (unsigned short)(0xbeef + seed);
  short i16v = (short)(-31000 + seed);
  signed char i8v = (signed char)(-91 + seed); /* 0xa5 + seed: high bit set */

  driver(i32v);
  driver(-i32v);

  print_hex((unsigned char *)&i32v, sizeof(i32v));
  print_hex((unsigned char *)&u32v, sizeof(u32v));
  print_hex((unsigned char *)&i64v, sizeof(i64v));
  print_hex((unsigned char *)&u16v, sizeof(u16v));
  print_hex((unsigned char *)&i16v, sizeof(i16v));
  print_hex((unsigned char *)&i8v, sizeof(i8v));

  print_hex_const((const unsigned char *)&i32v, sizeof(i32v));
  print_hex_const((const unsigned char *)&i64v, sizeof(i64v));

  // A view taken twice in a row must see the CURRENT value both times.
  i32v = i32v + 1;
  print_hex((unsigned char *)&i32v, sizeof(i32v));
  return 0;
}
