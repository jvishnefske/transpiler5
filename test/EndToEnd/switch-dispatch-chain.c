// REQUIRES: cargo
// FR-207 differential test for the ADMITTED side of the dispatch-path
// fall-through bound. FR-198 bounded the plain-body path; this file pins that
// the bound added on the `emitDispatchSwitch` path did not quietly narrow what
// that path still lowers, and -- the part `cargo build` cannot see -- that the
// duplicating structurization it hands to `lift-cf-to-scf` is still CORRECT
// right up to the limit.
//
// Three shapes, all of which route to the dispatch lowering because their
// labels are not top-level children of the switch body:
//   `nested_ladder`  a 32-section fall-through chain one compound down. This
//                    is exactly the bound's boundary (the limit is "> 32"),
//                    the shape whose 33rd section is refused, and the one
//                    whose blowup was measured: 14300 emitted lines / 1.11s
//                    here, 44236 / 9.72s at 48, 190635 / 192.70s at 80.
//   `duff_ladder`    Duff's device -- labels inside a do-while body, so the
//                    fall-through crosses a back edge -- swept over
//                    data-dependent trip counts and every residue entry.
//   `wide_break`     64 nested labels with NO chain (every section breaks).
//                    Twice the rejected label count and admitted, which is
//                    what makes the bound a chain bound rather than a size
//                    bound; it must still compute the right answers.
//
// The nested labels of `nested_ladder` and `wide_break` sit in a plain `{ }`
// block inside the switch body. It used to be `if (x >= 0) { ... }`, whose
// condition can never run (control enters only through the labels), so it
// was dead code; the block keeps the labels one compound down, which is all
// that routes the switch to the dispatch lowering.
//
// Every scrutinee is derived from `argc`, above and below the label range, so
// nothing folds at compile time and a miscompile cannot hide behind a
// constant. Byte-identical stdout and exit codes against the clang-built
// native binary are required.
//
// The three bodies are the subject, and static analysis reports each in
// every C spelling: case labels below the switch body (c:S916), more than 30
// switch cases (c:S1479) and no `default:` (c:S3562). So this file is the
// program's Sonar-clean TWIN with placeholder bodies, and emitrust-ast-probe's
// `dispatch-chains` mutation (tools/emitrust-ast-probe/EndToEndCases.cpp)
// writes the real ones into the parsed clang AST:
//   nested_ladder  `int acc = 0; switch (x) { { case k: acc += 7k % 13 + 1;
//                  __attribute__((fallthrough)); ... } } return acc;` for
//                  k = 0..31, no annotation after the last section;
//   duff_ladder    `int acc = 0; switch (x) { case 0: do { acc += 1; ...
//                  case k: acc += 5k % 11 + 1; ... } while (--n > 0); break;
//                  default: acc = -7; } return acc;` for k = 0..15, each
//                  section but the last annotated as falling through;
//   wide_break     `int acc = 0; switch (x) { { case k: acc += 3k % 17 + 1;
//                  break; ... } } return acc;` for k = 0..63.
// The changed unit goes through emitrust-cc's own import, lowering, actor
// lift and crate rendering (tools/emitrust-ast-probe/EndToEnd.cpp); the
// crate's stdout is diffed against Inputs/switch-dispatch-chain.expected,
// the stdout of clang's build of the changed unit printed back as C
// (scripts/ast-mutation-expected.py), which the ORIG lines rebuild on every
// run. PARITY shows the probe's path prints, for the unchanged twin, what
// `emitrust-cc --emit=rust` prints; REPARSE shows the built bodies are the
// tree clang builds from their C.
// RUN: emitrust-cc --emit=rust %s -o %t.twin-cc.rs
// RUN: emitrust-ast-probe --twin --emit=rust dispatch-chains %s > %t.twin-probe.rs
// RUN: diff %t.twin-cc.rs %t.twin-probe.rs
// RUN: emitrust-ast-probe --emit=check dispatch-chains %s | FileCheck %s --check-prefix=REPARSE
// REPARSE: shape: match
// RUN: emitrust-ast-probe --emit=crate -o %t.crate --crate-name switch_dispatch_chain dispatch-chains %s
// RUN: cargo build --release --offline --manifest-path %t.crate/Cargo.toml
// RUN: %t.crate/target/release/switch_dispatch_chain > %t.rust.out
// RUN: diff %S/Inputs/switch-dispatch-chain.expected %t.rust.out
// ORIG lines:
// RUN: emitrust-ast-probe --emit=c dispatch-chains %s > %t.orig.c
// RUN: clang -std=c11 -Werror=implicit-fallthrough %t.orig.c -o %t.native
// RUN: %t.native > %t.native.out
// RUN: diff %S/Inputs/switch-dispatch-chain.expected %t.native.out

int printf(const char *, ...);

/* Placeholder: the mutation writes the 32-section nested chain here. */
int nested_ladder(int x) { return x; }

/* Placeholder: the mutation writes Duff's device here. */
int duff_ladder(int x, int n) { return x + n; }

/* Placeholder: the mutation writes the 64 nested breaking sections here. */
int wide_break(int x) { return x; }

int main(int argc, char **argv) {
  int s = argc;
  int total = 0;
  for (int i = -3; i < 36; ++i) {
    int v = i * s;
    int a = nested_ladder(v);
    total += a;
    printf("nested %d %d\n", v, a);
  }
  for (int i = -3; i < 20; ++i) {
    int v = i * s;
    for (int t = 0; t < 4; ++t) {
      int b = duff_ladder(v, t * s + 1);
      total += b;
      printf("duff %d %d %d\n", v, t * s + 1, b);
    }
  }
  for (int i = -3; i < 68; ++i) {
    int v = i * s;
    int c = wide_break(v);
    total += c;
    printf("wide %d %d\n", v, c);
  }
  printf("total %d\n", total);
  return 0;
}
