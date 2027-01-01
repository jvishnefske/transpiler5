// C++20 `using enum E;` brings E's enumerators into scope, at namespace scope
// or in a function body. It has no run-time image: every use of an
// enumerator it introduced is still a DeclRefExpr naming the
// EnumConstantDecl, so the importer skips the declaration (and the
// UsingShadowDecl it adds for each enumerator) like a typedef. The emitted
// Rust is therefore byte-identical to that of the twin input, which spells
// every enumerator `Mode::Fast` and has no `using enum`, and the crate prints
// what the native build prints.
// REQUIRES: cargo
// RUN: emitrust-cc --emit=rust %s -o %t.rs
// RUN: emitrust-cc --emit=rust %S/Inputs/cpp-using-enum-twin.cpp -o %t.twin.rs
// RUN: diff %t.rs %t.twin.rs
// RUN: FileCheck %S/Inputs/cpp-using-enum.cpp.checks --input-file=%t.rs
// RUN: emitrust-cc --emit=crate %s -o %t.crate --build
// RUN: clang++ -std=c++23 %s -o %t.native
// RUN: %t.native > %t.native.out
// RUN: %t.crate/target/release/cpp_using_enum > %t.rust.out
// RUN: diff %t.native.out %t.rust.out

#include <print>
#include <utility>

enum class Mode { Slow = 1, Fast = 4 };

using enum Mode;

static int weight(Mode m) { return m == Fast ? 10 : 1; }

int pick(int n) {
  using enum Mode;
  Mode m = Slow;
  if (n > 2)
    m = Fast;
  return weight(m) + std::to_underlying(m);
}

int main(int argc, char **) {
  std::println("{} {}", pick(argc), pick(argc + 3));
  return 0;
}
