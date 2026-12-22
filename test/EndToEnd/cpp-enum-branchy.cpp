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
// RUN: emitrust-cc --emit=crate %s -o %t.crate --build
// RUN: clang++ -std=c++23 %s -o %t.native
// RUN: %t.native > %t.native.out
// RUN: %t.crate/target/release/cpp_enum_branchy > %t.rust.out
// RUN: diff %t.native.out %t.rust.out

#include <print>
#include <utility>

enum class Align { NONE, LEFT, RIGHT, CENTER };
enum Mode { OFF = 0, ON = 3, AUTO_M = 5 };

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
  if (n > 4) return AUTO_M;
  if (n > 1) return ON;
  return OFF;
}

int main(int argc, char **argv) {
  std::println("a {}", std::to_underlying(parse_align((char)('<' + argc - 1))));
  std::println("a2 {}", std::to_underlying(parse_align((char)('^' + argc - 1))));
  std::println("a3 {}", std::to_underlying(parse_align((char)('x' + argc))));
  std::println("m {} {} {}", (int)parse_mode(argc), (int)parse_mode(argc + 3),
         (int)parse_mode(argc - 1));
  return 0;
}
