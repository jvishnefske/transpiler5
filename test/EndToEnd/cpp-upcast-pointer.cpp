// REQUIRES: cargo
// FR-120 item 3: UPCAST pointer bindings (`Base *p = &d;`), byte-diffed
// against `clang++ -std=c++23`. Under W2.18's admission guard (single,
// public, non-virtual, non-polymorphic base chain) the hop path from the
// bound derived record to any viewed base record is UNIQUE and
// recomputable from the two types alone, so the pointer binds the WHOLE
// derived object and every use site re-derives the `member ["base"]`
// hops (`reconcileUpcastPlace`) -- no new binding kind, no new dialect
// op, pointer fully erased.
//
// THE SHADOWED-FIELD LEGS (`sf=`/`sw=`) ARE THE SOUNDNESS PIN for a
// missing reconcile. `emitPointerPlace` has no pointee type check and
// `emitrust.member` no field-existence check, so a naive peel that skips
// the hop projection hands `r->x` the DERIVED place: with `Derived`
// shadowing `Base::x` that crate COMPILES CLEAN and prints the wrong
// subobject (measured in the FR-120 spike) -- rustc cannot catch it, only
// this byte-diff can. The plain E0609 variant (no shadowing) under-pins
// the bug, which is why `Derived` here declares its own `x`.
//
// The rest of the matrix: inherited field READ and WRITE through the
// base pointer (`p->a`, `p->a += 3` landing on `d`), base method and
// MUTATING base method, the two-level A<-B<-C chain (one cast node, two
// recomputed hops), inherited access through a DERIVED-typed pointer
// (`pc->adda`/`pc->a`, the inheritance-invalid.cpp DERIVEDPTR pin moved
// forward -- no upcast at the binding, hops projected at the member),
// non-virtual name hiding (`p->tag()` binds Base::tag
// while `d.tag()` binds Derived::tag -- static binding is the admitted
// semantics), and a DROPPY base chain (`RB`/`RD`, the pin moved forward
// from inheritance-drop-invalid.cpp's UPCAST arm): `~RB` must run
// exactly once, at `rd`'s scope exit, with the pointer's mutation
// visible in the destructor's output.
//
// Every value derives from argc and objects live at function scope, so
// constant folding cannot hide a miscompile.
//
// Derived's `x` shadows Base::x and its `tag` hides Base::tag: the miscompile channels this file pins. Static analysis reports a shadowing or
// hiding member in every spelling (cpp:S2387, cpp:S1117, cpp:S1242), so this file is the program's
// Sonar-clean TWIN, where the derived members have names of their own, and
// emitrust-ast-probe's `shadowed-derived-members` mutation renames them in the parsed clang
// AST (every use already binds the member, as Sema binds the original
// spelling's uses). The changed unit goes through emitrust-cc's own import,
// lowering, actor lift and crate rendering
// (tools/emitrust-ast-probe/EndToEnd.cpp); the native is clang++'s build of
// the changed unit printed back as C++, whose stdout is also recorded in
// Inputs/cpp-upcast-pointer.expected (scripts/ast-mutation-expected.py). PARITY shows the
// probe's path prints, for the unchanged twin, what `emitrust-cc
// --emit=rust` prints; REPARSE shows every changed function is the tree
// clang builds from its C++; ORIGINAL pins the renamed members.
// RUN: emitrust-cc --emit=rust %s -o %t.twin-cc.rs
// RUN: emitrust-ast-probe --twin --emit=rust shadowed-derived-members %s > %t.twin-probe.rs
// RUN: diff %t.twin-cc.rs %t.twin-probe.rs
// RUN: emitrust-ast-probe --emit=check shadowed-derived-members %s | FileCheck %s --check-prefix=REPARSE
// REPARSE: shape: match
// RUN: emitrust-ast-probe --emit=c shadowed-derived-members %s | FileCheck %s --check-prefix=ORIGINAL
// ORIGINAL: struct Derived : Base {
// ORIGINAL: int x;
// ORIGINAL: int tag() const {
// RUN: emitrust-ast-probe --emit=crate -o %t.crate --crate-name cpp_upcast_pointer shadowed-derived-members %s
// RUN: cargo build --release --offline --manifest-path %t.crate/Cargo.toml
// RUN: emitrust-ast-probe --emit=c shadowed-derived-members %s > %t.orig.cpp
// RUN: clang++ -std=c++23 %t.orig.cpp -o %t.native
// RUN: %t.native > %t.native.out
// RUN: %t.crate/target/release/cpp_upcast_pointer > %t.rust.out
// RUN: diff %t.native.out %t.rust.out
// RUN: diff %S/Inputs/cpp-upcast-pointer.expected %t.native.out

#include <print>

struct A {
  int a;
  int geta() const { return a; }
  void adda(int d) { a += d; }
  int tag() const { return 1; }
};
struct B : A { int b; };
struct C : B { int c; };

// Non-virtual name hiding AND a shadowed data member: `Base *` accesses
// must bind Base's members, direct `Derived` accesses Derived's.
struct Base {
  int x;
  int tag() const { return 1; }
};
// Twin: the mutation renames `dx` to `x` (shadowing Base::x -- the
// missing-reconcile miscompile channel) and `dtag` to `tag` (hiding
// Base::tag).
struct Derived : Base {
  int dx;
  int dtag() const { return 2; }
};

// std::println may throw and a destructor must not: the line goes
// through a noexcept function.
static void rb_dtor_line(int a0) noexcept { std::println("~RB {}", a0); }

// A droppy base chain: the upcast binding must not disturb the
// single-run drop at the derived object's scope exit.
struct RB {
  RB(const RB &) = delete;
  RB &operator=(const RB &) = delete;
  int x;
  explicit RB(int v) : x(v) {}
  int get() const { return x; }
  void bump(int d) { x += d; }
  ~RB() { rb_dtor_line(x); }
};
struct RD : RB {
  int y;
  explicit RD(int v) : RB(v), y(v + 1) {}
};

int main(int argc, char **) {
  B d;
  d.a = argc;
  d.b = argc + 1;
  A *p = &d;
  p->adda(2); // mutating base method through Base*
  std::println("f={} m={} d={}", p->a, p->geta(), d.b);
  p->a += 3; // inherited field write through Base*
  std::println("w={}", d.a);
  C e;
  e.a = argc;
  e.b = 2;
  e.c = 3;
  A *q = &e; // two-level chain: one cast node, two recomputed hops
  q->adda(4);
  std::println("2l={} {}", q->a, q->geta());
  C *pc = &e; // DERIVED-typed pointer, inherited access (DERIVEDPTR flip)
  pc->adda(8);
  std::println("dp={} {} {}", pc->a, pc->geta(), pc->c);
  std::println("t={} {}", p->tag(), q->tag());
  Derived h;
  h.Base::x = argc;
  h.dx = argc + 10;
  Base *r = &h;
  std::println("h={} {}", r->tag(), h.dtag()); // name hiding: 1 then 2
  std::println("sf={} {}", r->x, h.dx);        // shadowed field: base then derived
  r->x += 5;                              // write must land on Base::x
  std::println("sw={} {}", h.Base::x, h.dx);
  RD rd(argc);
  RB *rp = &rd;
  rp->bump(2);
  std::println("r={}", rp->get());
  return 0; // ~RB runs here, exactly once, with the +2 visible
}
