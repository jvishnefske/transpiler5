// REQUIRES: cargo
// FR-130 increment 2 (dead-binding elimination), PURITY-GATE leg. Dropping a
// never-read binding together with every assignment that writes it is only
// sound when those assignments carry effect-free right-hand sides; deleting an
// assignment whose RHS is a CALL would silently delete the call. That is the
// one failure direction rustc cannot catch: `deny(unused_variables)` and
// `deny(unused_assignments)` are structurally blind here, because the emitter
// already `_`-prefixes a never-read binding's name. So this test pins the
// purity gate two ways at once, on the SCF-lowering shape that produces
// never-read bindings in bulk (Duff's device: an irreducible switch whose
// SSA destruction materializes a default-initialized `let mut` per carried
// value, written in every arm):
//   1. `side_total` is an observable accumulator bumped once per copy step;
//      if any dropped assignment ever took a `bump()` call with it, the
//      printed total changes and the byte-diff against the clang-built
//      native binary fails LOUDLY.
//   2. FileCheck on the emitted Rust pins that every `bump` call site
//      survives as its own statement -- the actual purity invariant, which
//      stdout equality alone would only sample.
// Native output is `5 10`.
//
// duff_call is Duff's device over a binding, `last`, that every section writes with a call and nothing reads. Static analysis reports those bodies in
// every C spelling (c:S916, c:S1854, c:S3562), so this file is the program's Sonar-clean
// TWIN and emitrust-ast-probe's `dead-binding-duff` mutation
// (tools/emitrust-ast-probe/EndToEndCases.cpp) makes the original in the
// parsed clang AST, the way Sema builds it from the original spelling. The
// changed unit goes through emitrust-cc's own import, lowering, actor lift
// and crate rendering (tools/emitrust-ast-probe/EndToEnd.cpp); the native
// is clang's build of the changed unit printed back as C, whose stdout is
// also recorded in Inputs/dead-binding-impure-rhs.expected (scripts/ast-mutation-expected.py).
// PARITY shows the probe's path prints, for the unchanged twin, what
// `emitrust-cc --emit=rust` prints; REPARSE shows every changed function is
// the tree clang builds from its C.
// RUN: emitrust-cc --emit=rust %s -o %t.twin-cc.rs
// RUN: emitrust-ast-probe --twin --emit=rust dead-binding-duff %s > %t.twin-probe.rs
// RUN: diff %t.twin-cc.rs %t.twin-probe.rs
// RUN: emitrust-ast-probe --emit=check dead-binding-duff %s | FileCheck %s --check-prefix=REPARSE
// REPARSE: shape: match
// RUN: emitrust-ast-probe --emit=crate -o %t.crate --crate-name dead_binding_impure_rhs dead-binding-duff %s
// RUN: cargo build --release --offline --manifest-path %t.crate/Cargo.toml
// RUN: emitrust-ast-probe --emit=c dead-binding-duff %s > %t.orig.c
// RUN: clang -std=c11 -Werror=implicit-fallthrough %t.orig.c -o %t.native
// RUN: %t.native > %t.native.out
// RUN: %t.crate/target/release/dead_binding_impure_rhs > %t.rust.out
// RUN: diff %t.native.out %t.rust.out
// RUN: diff %S/Inputs/dead-binding-impure-rhs.expected %t.native.out
// RUN: emitrust-ast-probe --emit=rust dead-binding-duff %s | FileCheck %s

// Eight call sites in the loop body (one per Duff residue arm) plus none
// elsewhere: each renders its own `let _vNN: i32 = self.tu0_bump(..);`
// statement, because an impure producer is never folded into an operand
// position. The binding is `_`-prefixed (the call's value is dead) yet the
// CALL itself must stay -- that is exactly the pair the purity gate protects.
// CHECK-COUNT-8: self.tu0_bump(
// CHECK-NOT: self.tu0_bump(

int printf(const char *, ...);
int side_total = 0;
static int bump(int x) { side_total += x; return side_total; }

/* The twin: the mutation declares `last`, makes each `bump(i);` the
   never-read store `last = bump(i);`, and sinks `case 7:` .. `case 1:`
   into the loop, one per section after the first (see the header). */
int duff_call(int count) {
  int i = 0;
  int n = (count + 7) / 8;
  switch (count % 8) {
  case 0:
    do {
      bump(i);
      i++;
      bump(i);
      i++;
      bump(i);
      i++;
      bump(i);
      i++;
      bump(i);
      i++;
      bump(i);
      i++;
      bump(i);
      i++;
      bump(i);
      i++;
    } while (--n > 0);
    break;
  case 1:
    printf("stand-in\n");
    break;
  default:
    printf("stand-in default\n");
    break;
  }
  return i;
}
int main(void) { printf("%d %d\n", duff_call(5), side_total); return 0; }
