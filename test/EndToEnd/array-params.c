// REQUIRES: cargo
// C99-36: differential end-to-end test for array parameters with decay
// semantics. Every bracketed form — unsized `a[]`, sized `a[40]`, the
// C99 minimum-length `a[static 4]`, and the qualifier forms `a[const]`
// and `a[volatile]` (which qualify the decayed pointer itself and are
// erased with it) — decays to a pointer parameter and rides the ordinary
// slice / scalar-reference classification. The array stays above the
// owner-promotion element limit so the plain slice path is what runs.
// The crate build and the clang-linked native binary must produce
// byte-identical stdout.
//
// The subject includes head4's `a[static 4]` and bump's `a[static 1]`, minimum-length parameters that still decay. Static analysis reports that construct in
// every C spelling (c:S1831), so this file is the program's Sonar-clean
// TWIN and emitrust-ast-probe's `static-array-params` mutation makes the change in the
// parsed clang AST, the way Sema builds it from the original spelling. The
// changed unit goes through emitrust-cc's own import, lowering, actor lift
// and crate rendering (tools/emitrust-ast-probe/EndToEnd.cpp); the native
// is clang's build of the changed unit printed back as C, whose first run's
// stdout is also recorded in Inputs/array-params.expected
// (scripts/ast-mutation-expected.py). PARITY shows the probe's path prints,
// for the unchanged twin, what `emitrust-cc --emit=rust` prints; REPARSE
// shows the changed unit is the tree clang builds from its C; ORIGINAL pins
// the changed spelling.
// RUN: emitrust-cc --emit=rust %s -o %t.twin-cc.rs
// RUN: emitrust-ast-probe --twin --emit=rust static-array-params %s > %t.twin-probe.rs
// RUN: diff %t.twin-cc.rs %t.twin-probe.rs
// RUN: emitrust-ast-probe --emit=check static-array-params %s | FileCheck %s --check-prefix=REPARSE
// REPARSE: shape: match
// RUN: emitrust-ast-probe --emit=c static-array-params %s | FileCheck %s --check-prefix=ORIGINAL
// ORIGINAL: int head4(const int a[static 4]) {
// ORIGINAL: void bump(int a[static 1]) {
// RUN: emitrust-ast-probe --emit=crate -o %t.crate --crate-name array_params static-array-params %s
// RUN: cargo build --release --offline --manifest-path %t.crate/Cargo.toml
// RUN: emitrust-ast-probe --emit=c static-array-params %s > %t.orig.c
// RUN: clang -std=c11 %t.orig.c -o %t.native
// RUN: %t.native > %t.native.out
// RUN: %t.crate/target/release/array_params > %t.rust.out
// RUN: diff %t.native.out %t.rust.out
// RUN: diff %S/Inputs/array-params.expected %t.native.out

int printf(const char *, ...);

int sum(const int a[], int n) {
  int s = 0;
  for (int i = 0; i < n; i++)
    s = s + a[i];
  return s;
}

int first(const int a[40]) {
  return a[0];
}

int head4(const int a[4]) {
  return a[0] + a[1] + a[2] + a[3];
}

int pick(const int a[const], int i) {
  return a[i];
}

void bump(int a[1]) {
  *a = *a + 1;
}

void vbump(int a[volatile]) {
  *a = *a + 7;
}

void doubles(int a[], int n) {
  for (int i = 0; i < n; i++)
    a[i] = a[i] * 2;
}

int main(void) {
  int arr[40];
  for (int i = 0; i < 40; i++)
    arr[i] = i - 3;
  printf("sum=%d\n", sum(arr, 40));
  printf("first=%d\n", first(arr));
  printf("head4=%d\n", head4(arr));
  printf("pick=%d\n", pick(arr, 17));
  doubles(arr, 40);
  printf("sum2=%d\n", sum(arr, 40));
  printf("head4b=%d\n", head4(arr));
  int x = 5;
  bump(&x);
  vbump(&x);
  printf("x=%d\n", x);
  /* An interior pointer into the array feeds the decayed parameters too. */
  printf("tail=%d\n", sum(&arr[35], 5));
  printf("tail0=%d\n", first(&arr[35]));
  return 0;
}
