// FR-116 DEFECT regression, manifestation 1 (the three-line repro): a
// non-const global READ FROM A C++ METHOD BODY used to break the crate
// outright. `emitrust.impl` carries the MLIR SymbolTable trait and
// `SymbolTable::getSymbolUses` does not traverse into nested symbol tables,
// so the actor plan (built from the FR-40 item graph, which deliberately
// skips every CXXMethodDecl) saw no access at all, localized the global
// into c_main, and the pass then erased it under the method's live
// reference -- the MLIR verifier, not the pass, reported the bug:
//   error: 'emitrust.global_load' op 'G' does not reference a valid
//   emitrust.global
// The fix is an impl-aware use scan in the pass. THIS IS THE "the global is
// NOT actor-lifted" PIN the conservative shape owes: the located demotion
// warning fires, and the emitted Rust keeps the proven-correct thread-local
// Cell form with the method reading it -- byte-diffed against clang++ in
// test/EndToEnd/cpp-method-global.cpp. The cost, stated plainly: any global
// touched from a method body never becomes an actor field.
//
// The globals are the subject, and static analysis reports every mutable
// namespace-scope variable (cpp:S5421), so this file is the program's
// Sonar-clean TWIN: `g` is static members of `Globals`, defined where the
// original declared them, and emitrust-ast-probe's `globals` case
// (tools/emitrust-ast-probe/DeclarationCases.cpp) turns them back into the
// namespace-scope globals in the parsed AST, every reference included, then
// runs emitrust-cc's own import, lowering, actor lift and rendering
// (`--emit=rust`). REPARSE shows the changed unit is the tree clang builds
// from the original's C++.
// RUN: emitrust-ast-probe --emit=check globals %s | FileCheck %s --check-prefix=REPARSE
// REPARSE: shape: match
// RUN: emitrust-ast-probe --emit=rust globals %s > %t.rs 2> %t.err
// RUN: FileCheck %s --check-prefix=WARN < %t.err
// RUN: FileCheck %s --check-prefix=RUST --implicit-check-not=GActor \
// RUN:   --implicit-check-not=Actor < %t.rs
//
// WARN: warning: actor lift: demoted g: global 'G' has a use outside the driver
//
// RUST: thread_local!
// RUST: static G: std::cell::Cell<i32>
// RUST: fn peek(&self) -> i32
// RUST: G.with(

#include <print>

struct Globals {
  static int g;
};
int Globals::g = 7;

struct S {
  int v;
  explicit S(int x) : v(x) {}
  int peek() const { return Globals::g + v; }
};

int main(int argc, char **) {
  S s(argc);
  std::println("{}", s.peek());
  return 0;
}
