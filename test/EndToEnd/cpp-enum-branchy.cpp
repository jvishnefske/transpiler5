// REQUIRES: cargo
// FR-113: branch merges with an ENUM result. A switch whose cases each
// return an enumerator (fmt's parse_align, the shape that kept every
// spdlog unit at 0/7) lifts through CF-to-SCF into an scf.index_switch
// with an !emitrust.enum result, and branchy early returns merge into an
// scf.if the same way; getDefaultValueAttr had no enum case, so BOTH
// shapes died as a NON-located `failed to legalize` that killed the whole
// unit -- for admitted unscoped enums too, pre-existing. The default is
// now the open enum's own `Name::default()` (every emitted enum_def
// carries an explicit `impl Default` returning its first variant, and the
// placeholder is dead: the SCF lowerings overwrite it on every branch).
// This leg byte-diffs both merge shapes, scoped and unscoped, with all
// selector values argc-derived so constant folding cannot hide the merge.
//
// Mode is the UNSCOPED enum of the scf.if shape, beside the scoped Align. Static analysis asks for `enum class` in
// every spelling of an unscoped enum (cpp:S3642), so this file is the
// program's Sonar-clean TWIN, with scoped enums and qualified enumerators,
// and emitrust-ast-probe's `branchy-mode` mutation unscopes them in the parsed clang
// AST (its function keeps the twin's `using enum Mode;`, legal over an
// unscoped enum too): the declaration (and, where the original names no underlying type,
// the integer type, promotion type and enumerator values Sema gives an
// unfixed enum), every enumerator reference, every `std::to_underlying(e)`
// (the original's `(int)e`; static analysis asks for to_underlying on an
// enum class, cpp:S7035), and the integral promotion of every operand of
// the enum's type. The changed unit goes through
// emitrust-cc's own import, lowering, actor lift and crate rendering
// (tools/emitrust-ast-probe/EndToEnd.cpp); the native is clang++'s build of
// the changed unit printed back as C++, whose first run's stdout is also
// recorded in Inputs/cpp-enum-branchy.expected (scripts/ast-mutation-expected.py). PARITY
// shows the probe's path prints, for the unchanged twin, what
// `emitrust-cc --emit=rust` prints; REPARSE shows every changed function
// and enum is what clang builds from the printed C++; ORIGINAL pins the
// unscoped declarations.
// RUN: emitrust-cc --emit=rust %s -o %t.twin-cc.rs
// RUN: emitrust-ast-probe --twin --emit=rust branchy-mode %s > %t.twin-probe.rs
// RUN: diff %t.twin-cc.rs %t.twin-probe.rs
// RUN: emitrust-ast-probe --emit=check branchy-mode %s | FileCheck %s --check-prefix=REPARSE
// REPARSE: shape: match
// RUN: emitrust-ast-probe --emit=c branchy-mode %s | FileCheck %s --check-prefix=ORIGINAL
// ORIGINAL: enum Mode {
// RUN: emitrust-ast-probe --emit=crate -o %t.crate --crate-name cpp_enum_branchy branchy-mode %s
// RUN: cargo build --release --offline --manifest-path %t.crate/Cargo.toml
// RUN: emitrust-ast-probe --emit=c branchy-mode %s > %t.orig.cpp
// RUN: clang++ -std=c++23 %t.orig.cpp -o %t.native
// RUN: %t.native > %t.native.out
// RUN: %t.crate/target/release/cpp_enum_branchy > %t.rust.out
// RUN: diff %t.native.out %t.rust.out
// RUN: diff %S/Inputs/cpp-enum-branchy.expected %t.native.out

#include <print>
#include <utility>

enum class Align { NONE, LEFT, RIGHT, CENTER };
enum class Mode { OFF = 0, ON = 3, AUTO_M = 5 };

// The scf.index_switch shape: scoped enum returned from switch cases.
static Align parse_align(char c) {
  using enum Align;
  switch (c) {
  case '<': return LEFT;
  case '>': return RIGHT;
  case '^': return CENTER;
  default: break;
  }
  return NONE;
}

// The scf.if shape: unscoped enum, branchy early returns.
static Mode parse_mode(int n) {
  using enum Mode;
  if (n > 4) return AUTO_M;
  if (n > 1) return ON;
  return OFF;
}

int main(int argc, char **argv) {
  std::println("a {}", std::to_underlying(parse_align((char)('<' + argc - 1))));
  std::println("a2 {}", std::to_underlying(parse_align((char)('^' + argc - 1))));
  std::println("a3 {}", std::to_underlying(parse_align((char)('x' + argc))));
  std::println("m {} {} {}", std::to_underlying(parse_mode(argc)),
               std::to_underlying(parse_mode(argc + 3)),
               std::to_underlying(parse_mode(argc - 1)));
  return 0;
}
