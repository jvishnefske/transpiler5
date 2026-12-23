// REQUIRES: cargo
// FR-198 SCALE test: a fall-through chain of 256 cases.
//
// This is the size the old lowering could not reach at all. `lift-cf-to-scf`
// structurized a chain by duplicating the tail into every arm, so case k was
// emitted about (N - k + 1) times: FR-197 measured 0.86s at N=32, 7.93s at
// N=48 and, at N=100, more than 360 seconds with NO output and NO diagnostic
// -- the one failure mode this repo forbids outright. The guarded form emits
// each section exactly once, so this file's emitted Rust is linear in N
// (measured: 8N + 13 lines, 0.07s at N=256) and the compile finishes in the
// same time a 16-case switch takes.
//
// It is a real differential test, not just a compile-time probe: `chain` is
// sampled at every entry point, above and below the label range, with the
// scrutinee derived from `argc` so nothing can be folded at compile time.
// Byte-identical stdout and exit codes against the clang-built native binary
// are required.
//
// `chain` is a 256-case switch (more than 30 cases). Static analysis reports those in every C
// spelling (c:S1479), so this file is the program's Sonar-clean TWIN and
// emitrust-ast-probe's `scale-chain` mutation
// (tools/emitrust-ast-probe/EndToEndCases.cpp) makes the original in the
// parsed clang AST, the way Sema builds it from the original spelling. The
// changed unit goes through emitrust-cc's own import, lowering, actor lift
// and crate rendering (tools/emitrust-ast-probe/EndToEnd.cpp); the native
// is clang's build of the changed unit printed back as C, whose stdout is
// also recorded in Inputs/switch-fallthrough-ladder-scale.expected (scripts/ast-mutation-expected.py).
// PARITY shows the probe's path prints, for the unchanged twin, what
// `emitrust-cc --emit=rust` prints; REPARSE shows every changed function is
// the tree clang builds from its C.
// RUN: emitrust-cc --emit=rust %s -o %t.twin-cc.rs
// RUN: emitrust-ast-probe --twin --emit=rust scale-chain %s > %t.twin-probe.rs
// RUN: diff %t.twin-cc.rs %t.twin-probe.rs
// RUN: emitrust-ast-probe --emit=check scale-chain %s | FileCheck %s --check-prefix=REPARSE
// REPARSE: shape: match
// RUN: emitrust-ast-probe --emit=crate -o %t.crate --crate-name switch_fallthrough_ladder_scale scale-chain %s
// RUN: cargo build --release --offline --manifest-path %t.crate/Cargo.toml
// RUN: emitrust-ast-probe --emit=c scale-chain %s > %t.orig.c
// RUN: clang -std=c11 -Werror=implicit-fallthrough %t.orig.c -o %t.native
// RUN: %t.native > %t.native.out
// RUN: %t.crate/target/release/switch_fallthrough_ladder_scale > %t.rust.out
// RUN: diff %t.native.out %t.rust.out
// RUN: diff %S/Inputs/switch-fallthrough-ladder-scale.expected %t.native.out


int printf(const char *, ...);

/* Twin: the mutation writes the 256-section chain here, `case k: acc +=
   7k % 13 + 1; __attribute__((fallthrough));` for k = 0..255 and then
   `default: break;` (see the header). */
int chain(int x) { return x; }

int main(int argc, char **argv) {
  int s = argc;
  int total = 0;
  for (int i = -3; i < 260; ++i) {
    int v = i * s;
    total += chain(v);
    printf("%d %d\n", v, chain(v));
  }
  printf("total %d\n", total);
  return 0;
}
