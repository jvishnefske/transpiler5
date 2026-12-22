// REQUIRES: cargo
// W2.19b: devirtualized single-object base pointer, end to end. THE
// oracle for the wave: the emitted crate's stdout is diffed byte for
// byte against a `clang++ -std=c++23` build of the identical source. The
// claim is that a pointer whose region binds EXACTLY ONE object has that
// object's dynamic type statically, so resolving a VIRTUAL call to the
// object's own final overrider -- as an ordinary `emitrust.method_call`,
// zero new ops, no trait, no dyn -- is exact C++ semantics. A
// compile-clean cargo build CANNOT see a wrong binding: every wrong
// resolution below (Der::calc vs Base::calc, Base::tag vs Der::tag,
// Base::fixed reached without the hop) compiles clean and prints
// different numbers; only this diff can catch it.
//
// The legD4 adversarial core: through ONE base pointer, a VIRTUAL call
// must resolve by the OBJECT's dynamic type (`p->calc()` -> Der::calc)
// while a NON-virtual call must resolve by the POINTER's static type
// (`p->tag()` -> Base::tag, though Der declares its own `tag` -- the
// value call `d.tag()` prints Der's answer beside it). Both rules ship
// in this wave and both are pinned by the same run. Also covered: an
// inherited virtual devirtualized THROUGH the base hop (`p->fixed()` --
// Der has no override, so the target is Base's own body on `d.base`); a
// SAME-TYPE local pointer virtual call (the W2.19a carve-out this wave
// flips); the 00901 corpus shape (virtual dtor PLUS a const virtual
// method, devirt through `Shape *`); and a DROPPY chain under a bound
// base pointer -- the pointer does not own, so `~RB` must run exactly
// once, AFTER "end", with the base-pointer mutation visible in the
// destructor's output (drop timing is the one channel a wrong ownership
// model would shift).
//
// Every value derives from argc and objects live at function scope, so
// constant folding cannot pre-compute the answers and hide a miscompile
// behind a compile-clean crate.
//
// Der's non-virtual `tag` hides Base::tag, so `p->tag()` binds Base::tag beside `d.tag()`. Static analysis reports a shadowing or
// hiding member in every spelling (cpp:S1242), so this file is the program's
// Sonar-clean TWIN, where the derived members have names of their own, and
// emitrust-ast-probe's `hidden-der-tag` mutation renames them in the parsed clang
// AST (every use already binds the member, as Sema binds the original
// spelling's uses). The changed unit goes through emitrust-cc's own import,
// lowering, actor lift and crate rendering
// (tools/emitrust-ast-probe/EndToEnd.cpp); the native is clang++'s build of
// the changed unit printed back as C++, whose stdout is also recorded in
// Inputs/cpp-devirt-base-pointer.expected (scripts/ast-mutation-expected.py). PARITY shows the
// probe's path prints, for the unchanged twin, what `emitrust-cc
// --emit=rust` prints; REPARSE shows every changed function is the tree
// clang builds from its C++; ORIGINAL pins the renamed members.
// RUN: emitrust-cc --emit=rust %s -o %t.twin-cc.rs
// RUN: emitrust-ast-probe --twin --emit=rust hidden-der-tag %s > %t.twin-probe.rs
// RUN: diff %t.twin-cc.rs %t.twin-probe.rs
// RUN: emitrust-ast-probe --emit=check hidden-der-tag %s | FileCheck %s --check-prefix=REPARSE
// REPARSE: shape: match
// RUN: emitrust-ast-probe --emit=c hidden-der-tag %s | FileCheck %s --check-prefix=ORIGINAL
// ORIGINAL: struct Der : Base {
// ORIGINAL: int tag() const {
// RUN: emitrust-ast-probe --emit=crate -o %t.crate --crate-name cpp_devirt_base_pointer hidden-der-tag %s
// RUN: cargo build --release --offline --manifest-path %t.crate/Cargo.toml
// RUN: emitrust-ast-probe --emit=c hidden-der-tag %s > %t.orig.cpp
// RUN: clang++ -std=c++23 %t.orig.cpp -o %t.native
// RUN: %t.native > %t.native.out
// RUN: %t.crate/target/release/cpp_devirt_base_pointer > %t.rust.out
// RUN: diff %t.native.out %t.rust.out
// RUN: diff %S/Inputs/cpp-devirt-base-pointer.expected %t.native.out

#include <print>

struct Base {
  int seed;
  virtual int calc() { return seed * 2; }
  virtual int fixed() { return 40 + seed; }
  int tag() const { return 100 + seed; }
};

struct Der : Base {
  int extra;
  int calc() override { return seed + extra; }
  int dtag() const { return 200 + seed; } // twin: renamed `tag`, hiding Base::tag
};

// The 00901 shape: virtual destructor AND a const virtual method.
struct Shape {
  virtual int sides() const { return 0; }
  virtual ~Shape() = default;
};
struct Tri : Shape {
  int sides() const override { return 3; }
};

struct S {
  int k;
  virtual int f() { return 1 + k; }
};

// std::println may throw and a destructor must not: the line goes
// through a noexcept function.
static void rb_dtor_line(int a0) noexcept { std::println("~RB {}", a0); }

// Droppy chain under a bound base pointer: the mutation through the
// pointer must be visible in the destructor's output, and the drop must
// run at the VALUE's scope exit (after "end"), exactly once.
struct RB {
  RB(const RB &) = delete;
  RB &operator=(const RB &) = delete;
  int v;
  explicit RB(int i) : v(i) {}
  int get() const { return v; }
  void add(int d) { v += d; }
  virtual ~RB() { rb_dtor_line(v); }
};
struct RD : RB {
  explicit RD(int i) : RB(i) {}
};

int main(int argc, char **) {
  Der d;
  d.seed = argc;
  d.extra = argc * 3;
  Base *p = &d;
  // Virtual-by-dynamic-type vs non-virtual-by-static-type through the
  // SAME pointer, with the value call's Der::tag answer beside it.
  std::println("{} {} {} {}", p->calc(), p->fixed(), p->tag(), d.dtag());

  Tri t;
  const Shape *s = &t;
  std::println("{} {}", s->sides(), t.sides());

  S sv;
  sv.k = argc + 4;
  S *q = &sv;
  std::println("{} {}", q->f(), (*q).f());

  RD rd(argc + 7);
  RB *pr = &rd;
  pr->add(argc);
  std::println("{}", pr->get());
  std::println("end");
  return 0;
}
