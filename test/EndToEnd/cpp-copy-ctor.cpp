// REQUIRES: cargo
// W2.23: user copy constructors, end to end. THE oracle for the wave: the
// emitted crate's stdout is diffed byte for byte against a
// `clang++ -std=c++23` build of the identical source. A copy constructor
// that COUNTS makes every copy directly observable, so this differential is
// the only thing that can see a materialized copy C++17 elides (or an
// elided copy C++ mandates) behind a compile-clean crate.
//
// This is the spike's full 7-row elision table, every row fixed by the
// standard (verified byte-identical across clang++, g++, AND both under
// -fno-elide-constructors):
//   T b = a;                 1 copy   (place-init)
//   take(a) by value         1 copy   (temp place, moved into the callee)
//   take(T(x)) prvalue arg   0 copies (guaranteed elision = absent AST node)
//   T f = factory(x);        0 copies (prvalue factory return, 00801's row)
//   two-return-object fn     1 copy   (NO NRVO flag with two candidates)
//   returning a by-value     2 copies (call-site copy + return copy)
//     parameter
//   m = a;                   0 copies (implicit operator= runs, memberwise)
// The ONE implementation-defined row -- the NRVO-candidate return -- is
// pinned REJECTED in test/Import/Cpp/copy-ctor-invalid.cpp.
//
// The counter is a global mutated inside a method (FR-116's lift demotes it
// with a warning), and -- the standing lesson -- it is NEVER read in the
// same full-expression as a copy: argument evaluation order is unspecified
// and was measured divergent between g++ and clang++.
//
// Every value derives from argc, so no constant folding can pre-compute the
// answers and hide a miscompile behind a compile-clean crate.
//
// The copy counter is a global, and static analysis reports every mutable
// namespace-scope variable (cpp:S5421), so this file is the program's
// Sonar-clean TWIN: each such global is a static member of `Globals` (or
// `StaticGlobals` for a `static` one), defined where the original declared
// it, and emitrust-ast-probe's `globals` case (tools/emitrust-ast-probe/
// DeclarationCases.cpp) turns them back into the namespace-scope globals in the
// parsed AST, every reference included. The changed unit goes through
// emitrust-cc's own import, lowering, actor lift and crate rendering; the
// native is clang's build of the changed unit printed back as C++, whose
// argc == 1 stdout is also recorded in Inputs/cpp-copy-ctor.expected
// (scripts/ast-mutation-expected.py). REPARSE shows the changed unit is the
// tree clang builds from that C++.
// RUN: emitrust-ast-probe --emit=check globals %s | FileCheck %s --check-prefix=REPARSE
// REPARSE: shape: match
// RUN: emitrust-ast-probe --emit=crate -o %t.crate --crate-name cpp_copy_ctor globals %s
// RUN: cargo build --release --offline --manifest-path %t.crate/Cargo.toml
// RUN: emitrust-ast-probe --emit=c globals %s > %t.orig.cpp
// RUN: clang++ -std=c++23 %t.orig.cpp -o %t.native
// RUN: %t.native > %t.native.out
// RUN: %t.crate/target/release/cpp_copy_ctor > %t.rust.out
// RUN: diff %t.native.out %t.rust.out
// RUN: diff %S/Inputs/cpp-copy-ctor.expected %t.native.out

#include <print>

struct Globals {
  static int copies;
};
int Globals::copies = 0;

struct Tracer {
  int v;
  explicit Tracer(int x) : v(x) {}
  Tracer(const Tracer &o) : v(o.v) { Globals::copies += 1; }
};

int take(Tracer t) { return t.v; }

Tracer factory(int x) { return Tracer(x); }

Tracer two_ret(int pick, int x) {
  Tracer p(x);
  Tracer q(x + 1);
  if (pick)
    return p;
  return q;
}

Tracer through(Tracer t) { return t; }

int main(int argc, char **argv) {
  Tracer a(argc + 40);
  Tracer b = a;
  std::println("init v={} copies={}", b.v, Globals::copies);
  Globals::copies = 0;
  int r1 = take(a);
  std::println("byval r={} copies={}", r1, Globals::copies);
  Globals::copies = 0;
  int r2 = take(Tracer(argc + 40));
  std::println("prvarg r={} copies={}", r2, Globals::copies);
  Globals::copies = 0;
  Tracer f = factory(argc + 40);
  std::println("factory v={} copies={}", f.v, Globals::copies);
  Globals::copies = 0;
  Tracer t2 = two_ret(argc, argc + 40);
  std::println("tworet v={} copies={}", t2.v, Globals::copies);
  Globals::copies = 0;
  Tracer th = through(a);
  std::println("through v={} copies={}", th.v, Globals::copies);
  Globals::copies = 0;
  Tracer m(argc);
  m = a;
  std::println("assign v={} copies={}", m.v, Globals::copies);
  return 0;
}
