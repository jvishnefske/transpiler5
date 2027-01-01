// REQUIRES: cargo
// FR-116, manifestation 1, end to end: a non-const global TOUCHED FROM A
// C++ METHOD BODY. Before the fix every shape below aborted the compile
// with `'emitrust.global_load' op 'G' does not reference a valid
// emitrust.global` -- the actor plan cannot see method bodies (they are not
// FR-40 item-graph nodes) and neither can the pass's SymbolTable use
// queries (an `emitrust.impl` is a nested symbol table), so the global was
// localized into c_main and then erased under a live reference. THIS TEST
// IS THE ORACLE for the fix: `cargo build` succeeding proves nothing here,
// because the demotion path rewrites where the global LIVES, so the crate's
// stdout is diffed byte for byte against a `clang++ -std=c++23` build of
// the identical source.
//
// Covered, all of them separately measured as verifier aborts before the
// fix: a READ from an ordinary method, a WRITE from a method (so the
// thread-local Cell must round-trip a store, not just a load), a read from
// a CONSTRUCTOR member-initializer list, a write from a W2.17 DESTRUCTOR
// body (an access that happens at a point no call site names), a read from
// a method of a W2.16 CLASS-TEMPLATE instantiation at two instantiations,
// and a global touched from BOTH a method and c_main (the mixed shape,
// where the driver-local plan was not even wrong about c_main).
//
// Every value derives from argc, so no constant folding can pre-compute the
// answers and hide a miscompile behind a compile-clean crate.
//
// The globals are the subject, and static analysis reports every mutable
// namespace-scope variable (cpp:S5421), so this file is the program's
// Sonar-clean TWIN: each such global is a static member of `Globals` (or
// `StaticGlobals` for a `static` one), defined where the original declared
// it, and emitrust-ast-probe's `globals` case (tools/emitrust-ast-probe/
// DeclarationCases.cpp) turns them back into the namespace-scope globals in the
// parsed AST, every reference included. The changed unit goes through
// emitrust-cc's own import, lowering, actor lift and crate rendering; the
// native is clang's build of the changed unit printed back as C++, whose
// argc == 1 stdout is also recorded in Inputs/cpp-method-global.expected
// (scripts/ast-mutation-expected.py). REPARSE shows the changed unit is the
// tree clang builds from that C++.
// RUN: emitrust-ast-probe --emit=check globals %s | FileCheck %s --check-prefix=REPARSE
// REPARSE: shape: match
// RUN: emitrust-ast-probe --emit=crate -o %t.crate --crate-name cpp_method_global globals %s
// RUN: cargo build --release --offline --manifest-path %t.crate/Cargo.toml
// RUN: emitrust-ast-probe --emit=c globals %s > %t.orig.cpp
// RUN: clang++ -std=c++23 %t.orig.cpp -o %t.native
// RUN: %t.native > %t.native.out
// RUN: %t.crate/target/release/cpp_method_global > %t.rust.out
// RUN: diff %t.native.out %t.rust.out
// RUN: diff %S/Inputs/cpp-method-global.expected %t.native.out

#include <print>

struct Globals {
  static int g_read;
  static int g_write;
  static int g_ctor;
  static int g_dtor;
  static int g_tmpl;
  static int g_both;
};
int Globals::g_read = 7;
int Globals::g_write = 0;
int Globals::g_ctor = 3;
int Globals::g_dtor = 0;
int Globals::g_tmpl = 11;
int Globals::g_both = 5;

struct Peek {
  int v;
  explicit Peek(int x) : v(x) {}
  int peek() const { return Globals::g_read + v; }
  void stir(int d) const { Globals::g_write = Globals::g_write + d + v; }
};

struct CtorRead {
  int v;
  explicit CtorRead(int x) : v(x + Globals::g_ctor) {}
  int get() const { return v; }
};

// std::println may throw and a destructor must not: the line goes
// through a noexcept function.
static void dtorwrite_dtor_line(int a0, int a1) noexcept { std::println("dtor {} -> {}", a0, a1); }
struct DtorWrite {
  DtorWrite(const DtorWrite &) = delete;
  DtorWrite &operator=(const DtorWrite &) = delete;
  int v;
  explicit DtorWrite(int x) : v(x) {}
  ~DtorWrite() { Globals::g_dtor = Globals::g_dtor + v; dtorwrite_dtor_line(v, Globals::g_dtor); }
};

static void run_dtor(int n) {
  DtorWrite a(n);
  DtorWrite b(n + 1);
}

template <typename T>
struct W {
  T v;
  explicit W(T x) : v(x) {}
  T peek() { return v + (T)Globals::g_tmpl; }
};

struct Both {
  int v;
  explicit Both(int x) : v(x) {}
  int peek() const { return Globals::g_both + v; }
};

int main(int argc, char **) {
  Peek p(argc);
  int a = p.peek();
  p.stir(argc);
  p.stir(argc + 1);
  CtorRead c(argc);
  run_dtor(argc + 1);
  W wi(argc * 2);
  W<long> wl(argc + 4);
  Both b(argc);
  Globals::g_both = Globals::g_both + argc;
  std::println("a={} write={} c={} dtor={} wi={} wl={} b={} both={}", a, Globals::g_write,
         c.get(), Globals::g_dtor, wi.peek(), (int)wl.peek(), b.peek(), Globals::g_both);
  return 0;
}
