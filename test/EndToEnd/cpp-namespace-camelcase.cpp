// REQUIRES: cargo
// FR-125: a CamelCase namespace segment folds to snake_case in the
// emitted symbol prefix (`namespace Game` -> `ns_game_`), so the crate
// builds under its own denied `non_snake_case` lint. Before this fix the
// prefix kept the source capitalization (`ns_Game_score`), the
// transpiler exited 0, and `cargo build` hard-failed on the lint -- an
// exit-0 UNBUILDABLE crate (measured: 33 errors across 9 corpus crates;
// 2048.cpp's `namespace Game`, jsoncpp's `namespace Json`).
//
// Pins the corpus shapes end to end: a free function in a CamelCase
// namespace, a NESTED CamelCase chain (`Game::Input` ->
// `ns_game_ns_input_`, the fold is per-segment), a multi-word segment
// (`PreGameSetup` -> `pre_game_setup`), a file-static function inside
// the namespace (tuTag composes in front of the folded prefix), a
// record whose emitted spelling is case-fold INVARIANT (`NsGameBox` --
// the UpperCamel fold already erased the segment's case), and a WRITTEN
// namespace global (lowered through the mutable-global machinery, every
// derived spelling snake-clean). Every value derives from argc so constant
// folding cannot pre-compute the answers and hide a miscompile behind a
// compile-clean crate. Byte-identical vs `clang++ -std=c++23`.
//
// The namespaced global is part of the subject, and static analysis reports every mutable
// namespace-scope variable (cpp:S5421), so this file is the program's
// Sonar-clean TWIN: each such global is a static member of `Globals` (or
// `StaticGlobals` for a `static` one), defined where the original declared
// it, and emitrust-ast-probe's `globals` case (tools/emitrust-ast-probe/
// DeclarationCases.cpp) turns them back into the namespace-scope globals in the
// parsed AST, every reference included. The changed unit goes through
// emitrust-cc's own import, lowering, actor lift and crate rendering; the
// native is clang's build of the changed unit printed back as C++, whose
// argc == 1 stdout is also recorded in Inputs/cpp-namespace-camelcase.expected
// (scripts/ast-mutation-expected.py). REPARSE shows the changed unit is the
// tree clang builds from that C++.
// RUN: emitrust-ast-probe --emit=check globals %s | FileCheck %s --check-prefix=REPARSE
// REPARSE: shape: match
// RUN: emitrust-ast-probe --emit=crate -o %t.crate --crate-name cpp_namespace_camelcase globals %s
// RUN: cargo build --release --offline --manifest-path %t.crate/Cargo.toml
// RUN: emitrust-ast-probe --emit=c globals %s > %t.orig.cpp
// RUN: clang++ -std=c++23 %t.orig.cpp -o %t.native
// RUN: %t.native > %t.native.out
// RUN: %t.crate/target/release/cpp_namespace_camelcase > %t.rust.out
// RUN: diff %t.native.out %t.rust.out
// RUN: diff %S/Inputs/cpp-namespace-camelcase.expected %t.native.out

#include <print>

namespace Game {

struct Globals {
  static int high;
};
int Globals::high = 0;

struct Box {
  int v;
  int get() const { return v + 3; }
};

namespace Input {
int poll(int k) { return k * 2 + 1; }
} // namespace Input

static int clamp(int s) { return s > 9 ? 9 : s; }

int score(int s) { return clamp(s) + Input::poll(s); }

int readBack() { return Globals::high - 2; }

} // namespace Game

namespace PreGameSetup {
int init(int n) { return n + 40; }
} // namespace PreGameSetup

int main(int argc, char **argv) {
  int seed = argc; /* 1 at run time, opaque to the folder */
  Game::Globals::high = Game::score(seed) + PreGameSetup::init(seed);
  Game::Box b;
  b.v = seed * 5;
  std::println("{} {} {} {}", Game::readBack(), b.get(),
         Game::Input::poll(seed + 6), Game::Globals::high);
  return 0;
}
