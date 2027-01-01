// REQUIRES: cargo
// CTS-F (00210) local void* fn-holder, differential end-to-end test:
// transpile to a cargo crate, build it, and compare its stdout against
// the natively compiled C program. A local `void *` holds the address of
// a function and is only ever called through explicit casts to the exact
// signature — both 00210 attributed cast spellings — plus a second
// holder initialized with the decayed (no ampersand) spelling. The
// printed values flow through the returned data (a global seed recomputed
// from the first call's result feeds the second call), not constants
// alone, and main returns 0 only if all three indirect calls agree.
// The program has no UB.
//
// The second holder's initializer is the DECAYED function designator `times7`, beside the first holder's `&times7`. Static analysis reports that construct in
// every C spelling (c:S936), so this file is the program's Sonar-clean
// TWIN and emitrust-ast-probe's `decay-holder` mutation makes the change in the
// parsed clang AST, the way Sema builds it from the original spelling. The
// changed unit goes through emitrust-cc's own import, lowering, actor lift
// and crate rendering (tools/emitrust-ast-probe/EndToEnd.cpp); the native
// is clang's build of the changed unit printed back as C, whose first run's
// stdout is also recorded in Inputs/fnptr-void-local.expected
// (scripts/ast-mutation-expected.py). PARITY shows the probe's path prints,
// for the unchanged twin, what `emitrust-cc --emit=rust` prints; REPARSE
// shows the changed unit is the tree clang builds from its C; ORIGINAL pins
// the changed spelling.
// RUN: emitrust-cc --emit=rust %s -o %t.twin-cc.rs
// RUN: emitrust-ast-probe --twin --emit=rust decay-holder %s > %t.twin-probe.rs
// RUN: diff %t.twin-cc.rs %t.twin-probe.rs
// RUN: emitrust-ast-probe --emit=check decay-holder %s | FileCheck %s --check-prefix=REPARSE
// REPARSE: shape: match
// RUN: emitrust-ast-probe --emit=c decay-holder %s | FileCheck %s --check-prefix=ORIGINAL
// ORIGINAL: void *fp2 = times7;
// RUN: emitrust-ast-probe --emit=crate -o %t.crate --crate-name fnptr_void_local decay-holder %s
// RUN: cargo build --release --offline --manifest-path %t.crate/Cargo.toml
// RUN: emitrust-ast-probe --emit=c decay-holder %s > %t.orig.c
// RUN: clang -std=c11 %t.orig.c -o %t.native
// RUN: %t.native > %t.native.out
// RUN: %t.crate/target/release/fnptr_void_local > %t.rust.out
// RUN: diff %t.native.out %t.rust.out
// RUN: diff %S/Inputs/fnptr-void-local.expected %t.native.out

#include <stdio.h>

#define ATTR __attribute__((__noinline__))

int seed = 6;

int ATTR times7(void) { return seed * 7; }

int main(void) {
  void *fp = &times7;
  void *fp2 = &times7; /* the decayed spelling (see above), second holder */
  int a;
  int b;

  a = ((ATTR int (*)(void))fp)();
  printf("%i\n", a);

  seed = a - 36; /* recompute the seed from the returned value */

  b = ((int (ATTR *)(void))fp)();
  printf("%i\n", b);

  return (a - b) + (b - ((int (*)(void))fp2)());
}
