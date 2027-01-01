// REQUIRES: cargo
// C99-7: differential end-to-end test for type qualifiers on the
// accepted side. const globals (scalar and array) become immutable Rust
// statics, a `static const` local becomes a mangled const module
// global, const locals (scalar and aggregate) keep their ordinary
// lowering, a const pointee parameter classifies like its unqualified
// spelling (mut_ref or slice per the region analysis), restrict is
// accepted and ignored, and qualification-only pointer casts (adding
// and dropping const) are transparent. Everything is reported via
// printf so diff covers the observable behavior. --release matches the
// C wrap-on-overflow semantics; values here stay small anyway.
//
// The subject includes `restrict` on deref_restrict's and sum_restrict's pointers (accepted and ignored) and cast_qualifiers' qualification-dropping `(int *)cp`. Static analysis reports that construct in
// every C spelling (c:S1836, c:S859), so this file is the program's Sonar-clean
// TWIN and emitrust-ast-probe's `qualifiers-program` mutation makes the change in the
// parsed clang AST, the way Sema builds it from the original spelling. The
// changed unit goes through emitrust-cc's own import, lowering, actor lift
// and crate rendering (tools/emitrust-ast-probe/EndToEnd.cpp); the native
// is clang's build of the changed unit printed back as C, whose first run's
// stdout is also recorded in Inputs/qualifiers.expected
// (scripts/ast-mutation-expected.py). PARITY shows the probe's path prints,
// for the unchanged twin, what `emitrust-cc --emit=rust` prints; REPARSE
// shows the changed unit is the tree clang builds from its C; ORIGINAL pins
// the changed spelling.
// RUN: emitrust-cc --emit=rust %s -o %t.twin-cc.rs
// RUN: emitrust-ast-probe --twin --emit=rust qualifiers-program %s > %t.twin-probe.rs
// RUN: diff %t.twin-cc.rs %t.twin-probe.rs
// RUN: emitrust-ast-probe --emit=check qualifiers-program %s | FileCheck %s --check-prefix=REPARSE
// REPARSE: shape: match
// RUN: emitrust-ast-probe --emit=c qualifiers-program %s | FileCheck %s --check-prefix=ORIGINAL
// ORIGINAL: int deref_restrict(const int *restrict p) {
// ORIGINAL: int sum_restrict(const int *restrict a, int n) {
// ORIGINAL: int *mp = (int *)cp;
// RUN: emitrust-ast-probe --emit=crate -o %t.crate --crate-name qualifiers qualifiers-program %s
// RUN: cargo build --release --offline --manifest-path %t.crate/Cargo.toml
// RUN: emitrust-ast-probe --emit=c qualifiers-program %s > %t.orig.c
// RUN: clang -std=c11 %t.orig.c -o %t.native
// RUN: %t.native > %t.native.out
// RUN: %t.crate/target/release/qualifiers > %t.rust.out
// RUN: diff %t.native.out %t.rust.out
// RUN: diff %S/Inputs/qualifiers.expected %t.native.out

int printf(const char *, ...);

const int SCALE = 3;
const short STEPS[4] = {1, 2, 3, 4};

int read_const(const int *p) { return *p; }

int scale_by(const int factor) { return factor * SCALE; }

int deref_restrict(const int *p) { return *p + 1; }

int sum_restrict(const int *a, int n) {
  int s = 0;
  for (int i = 0; i < n; i++)
    s = s + a[i];
  return s;
}

int cast_qualifiers(void) {
  int x = 9;
  const int *cp = (const int *)&x;  /* add const */
  int *mp = &x;
  *mp = 11;
  return *cp;
}

int string_arg(void) {
  const char *s = "quals";
  int n = 0;
  while (*s) {
    n++;
    s++;
  }
  return n;
}

int main(void) {
  const int local = 5;
  const int arr[2] = {10, 20};
  static const int cached = 40;

  printf("read_const %d\n", read_const(&local));
  printf("arr %d %d\n", arr[0], arr[1]);
  printf("scale_by %d\n", scale_by(7));
  int y = 6;
  printf("deref_restrict %d\n", deref_restrict(&y));
  int buf[3] = {7, 8, 9};
  printf("sum_restrict %d\n", sum_restrict(buf, 3));
  printf("cast_qualifiers %d\n", cast_qualifiers());
  printf("string_arg %d\n", string_arg());
  printf("globals %d %d\n", SCALE, cached);
  int t = 0;
  for (int i = 0; i < 4; i++)
    t = t + STEPS[i];
  printf("steps %d\n", t);
  return 0;
}
