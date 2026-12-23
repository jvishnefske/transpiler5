// REQUIRES: cargo
// The RUNTIME oracle for the enum half of FR-108's namespace prefix.
//
// `cargo build` succeeding is compile-only evidence and cannot see a
// miscompile, and the failure this fix closes is exactly the kind a
// compile-clean crate hides: before the prefix, two same-shape enums in
// different namespaces MERGED into one Rust type, so every use site of the
// second resolved to the first's constants. Shapes that differ merely got
// refused loudly; shapes that agree were silently unified. This file diffs
// the built crate's stdout against the clang++-built native so both halves
// are observable.
//
// Every value derives from argc, so constant folding cannot pre-compute the
// answers and hide a miscompile behind a crate that builds. The pairs are
// chosen so a merge would be VISIBLE: `ns::Color::Red` (10) beside
// `::Color::Blue` (1) differ, and `p::E::A` (6) beside `q::E::A` (7)
// differ under an identical enumerator spelling -- the shape a bare-name
// key would have refused outright and a shape-keyed merge would have
// silently unified.
//
// The prefix ladder is exercised end to end: global vs `ns::`, a NESTED
// namespace, an anonymous namespace, and an enum inside `extern "C" { }`
// nested in a namespace (a LinkageSpecDecl is transparent and must
// contribute nothing beyond the enclosing namespace's prefix). Byte-
// identical vs `clang++ -std=c++23`.
//
// The seven enums of the prefix ladder are UNSCOPED, as in the program the namespace-prefix fix was measured on. Static analysis asks for `enum class` in
// every spelling of an unscoped enum (cpp:S3642), so this file is the
// program's Sonar-clean TWIN, with scoped enums and qualified enumerators,
// and emitrust-ast-probe's `namespace-enums` mutation unscopes them in the parsed clang
// AST: the declaration (and, where the original names no underlying type,
// the integer type, promotion type and enumerator values Sema gives an
// unfixed enum), every enumerator reference, every `std::to_underlying(e)`
// (the original's `(int)e`; static analysis asks for to_underlying on an
// enum class, cpp:S7035), and the integral promotion of every operand of
// the enum's type. The changed unit goes through
// emitrust-cc's own import, lowering, actor lift and crate rendering
// (tools/emitrust-ast-probe/EndToEnd.cpp); the native is clang++'s build of
// the changed unit printed back as C++, whose first run's stdout is also
// recorded in Inputs/cpp-namespace-enums.expected (scripts/ast-mutation-expected.py). PARITY
// shows the probe's path prints, for the unchanged twin, what
// `emitrust-cc --emit=rust` prints; REPARSE shows every changed function
// and enum is what clang builds from the printed C++; ORIGINAL pins the
// unscoped declarations.
// RUN: emitrust-cc --emit=rust %s -o %t.twin-cc.rs
// RUN: emitrust-ast-probe --twin --emit=rust namespace-enums %s > %t.twin-probe.rs
// RUN: diff %t.twin-cc.rs %t.twin-probe.rs
// RUN: emitrust-ast-probe --emit=check namespace-enums %s | FileCheck %s --check-prefix=REPARSE
// REPARSE: shape: match
// RUN: emitrust-ast-probe --emit=c namespace-enums %s | FileCheck %s --check-prefix=ORIGINAL
// ORIGINAL: enum Color {
// ORIGINAL: enum Color {
// ORIGINAL: enum Depth {
// ORIGINAL: enum Hidden {
// ORIGINAL: enum Cfg {
// ORIGINAL: enum E {
// ORIGINAL: enum E {
// RUN: emitrust-ast-probe --emit=crate -o %t.crate --crate-name cpp_namespace_enums namespace-enums %s
// RUN: cargo build --release --offline --manifest-path %t.crate/Cargo.toml
// RUN: emitrust-ast-probe --emit=c namespace-enums %s > %t.orig.cpp
// RUN: clang++ -std=c++23 %t.orig.cpp -o %t.native
// RUN: %t.native > %t.native.out
// RUN: %t.crate/target/release/cpp_namespace_enums > %t.rust.out
// RUN: diff %t.native.out %t.rust.out
// RUN: diff %S/Inputs/cpp-namespace-enums.expected %t.native.out

#include <print>
#include <utility>

enum class Color { Blue = 1, Black = 2 };

namespace ns {
enum class Color { Red = 10, Green = 20 };
} // namespace ns

namespace a::b {
enum class Depth { Two = 3, Four = 6 };
} // namespace a::b

namespace {
enum class Hidden { Shy = 4 };
} // namespace

namespace cfgns {
extern "C" {
enum class Cfg { CfgOn = 5 };
}
} // namespace cfgns

namespace p {
enum class E { A = 6 };
} // namespace p

namespace q {
enum class E { A = 7 };
} // namespace q

static int widen(Color g, ns::Color n) {
  return std::to_underlying(g) * 100 + std::to_underlying(n);
}

int main(int argc, char **argv) {
  int seed = argc; /* 1 at run time, opaque to the folder */
  Color g = Color::Black;
  if (seed > 0)
    g = Color::Blue;
  ns::Color n = ns::Color::Green;
  if (seed > 0)
    n = ns::Color::Red;
  a::b::Depth d = a::b::Depth::Two;
  if (seed > 1)
    d = a::b::Depth::Four;
  Hidden h = Hidden::Shy;
  cfgns::Cfg c = cfgns::Cfg::CfgOn;
  p::E pe = p::E::A;
  q::E qe = q::E::A;
  std::println("{} {} {} {} {} {} {}", std::to_underlying(g) * seed,
               std::to_underlying(n) * seed, std::to_underlying(d) * seed,
               std::to_underlying(h) * seed, std::to_underlying(c) * seed,
               std::to_underlying(pe) * seed, std::to_underlying(qe) * seed);
  std::println("{}", widen(g, n) + seed);
  // A merge of `p::E` into `q::E` (or the reverse) would make this compare
  // equal; two distinct types with distinct constants makes it 6 != 7.
  std::println("{}",
               (std::to_underlying(pe) == std::to_underlying(qe) ? 0 : 1) * seed);
  return 0;
}
