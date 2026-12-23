// FR-116 DEFECT regression, manifestation 2: a global bumped by a FREE
// FUNCTION that is CALLED FROM A C++ METHOD BODY. Here the plan is right
// about the global -- `bump` really is the sole owner, so `GActor` is a
// legitimate actor -- but renaming `bump` into `GActor::bump` leaves the
// method body calling a free function that no longer exists, and the crate
// died at rustc with `error[E0425]: cannot find function 'bump' in this
// scope`. Method call sites are invisible to the plan (methods are not
// item-graph nodes) AND to the pass's SymbolTable use queries (an
// `emitrust.impl` is a nested symbol table), so nothing caught it.
//
// Pins: the demotion warning is LOCATED ON THE METHOD-BODY CALL SITE, not
// on the arm's definition; the emitted Rust keeps `bump` a free function
// next to a thread-local global with no GActor anywhere; and -- the
// CONTAINMENT pin -- `solo`, whose owner is never named from a method,
// still lifts into a real `SoloActor`. The conservative shape's cost is
// per-cluster, not program-wide.
//
// The globals are the subject, and static analysis reports every mutable
// namespace-scope variable (cpp:S5421), so this file is the program's
// Sonar-clean TWIN: `g` and `solo` are static members of `Globals`, defined where the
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
// RUN: FileCheck %s --check-prefix=RUST --implicit-check-not=GActor < %t.rs
//
// WARN: actor-lift-cpp-method-arm.cpp:[[#@LINE+32]]:{{[0-9]+}}: warning: actor lift: demoted GActor: arm 'bump' is referenced from a method body
//
// RUST: thread_local!
// RUST: static G: std::cell::Cell<i32>
// RUST: fn bump(d: i32) -> i32
// RUST: struct SoloActor
// RUST: impl SoloActor
// FR-110 asymmetry pin: the actor-lift member keeps its own un-prefixed
// symbol (`solo_bump` -- a Phase-4 owner method, never struct-prefixed,
// never stripped), while the genuine C++ method sheds its `s_` mangle.
// RUST: fn solo_bump(&mut self, d: i32) -> i32
// RUST: fn step(&self) -> i32
// RUST: bump(self.v)

#include <print>

struct Globals {
  static int g;
  static int solo;
};
int Globals::g = 7;

int bump(int d) { Globals::g = Globals::g + d; return Globals::g; }

// Never named from a method body: this cluster must keep lifting.
int Globals::solo = 100;

int solo_bump(int d) { Globals::solo = Globals::solo + d; return Globals::solo; }

struct S {
  int v;
  explicit S(int x) : v(x) {}
  int step() const { return bump(v); }
};

int main(int argc, char **) {
  S s(argc);
  std::println("{} {}", s.step(), solo_bump(argc));
  return 0;
}
