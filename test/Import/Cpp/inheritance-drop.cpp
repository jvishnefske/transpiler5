// RUN: emitrust-import-c %s | FileCheck %S/Inputs/inheritance-drop.checks
// RUN: emitrust-import-c %s | FileCheck %S/Inputs/inheritance-drop.checks --check-prefix=NODTOR
// RUN: emitrust-cc --emit=rust %s | FileCheck %S/Inputs/inheritance-drop.checks --check-prefix=RUST
// RUN: emitrust-cc --emit=rust %s | FileCheck %S/Inputs/inheritance-drop.checks --check-prefix=RUSTNODROP

// W2.26: polymorphic RAII, value-only subset -- TRANSITIVE has_drop. This
// file pins the import-level shape of destructor-carrying INHERITANCE
// chains; the byte-diff oracle is test/EndToEnd/cpp-inheritance-drop.cpp
// and corpus entry test/Cpp17Suite/Inputs/01008.cpp.
//
// The invariant pinned here, per shape:
//
// 1. THE MERELY-INHERITING SYNTHESIS: a derived class with no `~D` of its
//    own over a droppy base gets ONLY a transitive `emitrust.has_drop` on
//    its struct_def -- NO `impl Drop`, no `<D>_dtor` func (the NODTOR
//    prefix). Rust's field-drop glue runs `~B` exactly once (measured
//    byte-identical at one, two and three levels). The attr is what makes
//    the emitter suppress `Copy` (the forgotten-case backstop is a LOUD
//    rustc E0204: derive(Copy) beside the base field's Drop) and keep
//    every binding of the class live.
// 2. The transitive predicate recurses the WHOLE single-base chain: a
//    droppy ROOT under a dtor-less middle AND leaf still marks every
//    class in the chain (L below).
// 3. A derived class WITH its own destructor keeps the W2.17 image
//    (has_drop + drop_impl); its drop body runs BEFORE the base field's
//    drop, which is exactly C++'s derived-body-then-base order.
// 4. THE EMPTY DROPPY BASE is MATERIALIZED as a real zero-field
//    struct_def with its own Drop impl, not skipped like a non-droppy
//    empty base -- skipping it was the measured ~Shape-loss trap (the
//    derived object would never run `~Shape` at all).
// 5. A class whose SOLE virtual member is the destructor is admitted as a
//    value (destruction of a value is static; every site where dynamism
//    could be observed -- new, upcast, virtual member call through a
//    pointer -- is already a located rejection). Since W2.19a other
//    virtual methods no longer reject the class either
//    (virtual-methods-values.cpp); the dynamic uses stay pinned in
//    inheritance-drop-invalid.cpp.

#include <print>

struct B {
  int x;
  explicit B(int v) : x(v) { std::println("ctor B {}", x); }
  ~B() { trace_drop_B(); }
  B(const B &) = delete;
  B &operator=(const B &) = delete;
  void trace_drop_B() const noexcept { std::println("~B {}", x); }
};

// Merely inheriting: transitive has_drop, no dtor func of its own.
struct D : B {
  int y;
  D(int a, int b) : B(a), y(b) {}
};

// Derived WITH its own destructor: has_drop plus a real drop_impl.
struct E : B {
  int z;
  E(int a, int b) : B(a), z(b) {}
  ~E() { trace_drop_E(); }
  E(const E &) = delete;
  E &operator=(const E &) = delete;
  void trace_drop_E() const noexcept { std::println("~E {}", z); }
};

// Three levels, droppy ROOT only: the recursion walks the whole chain.
struct M : B {
  int m;
  M(int a, int b) : B(a), m(b) {}
};
struct L : M {
  int l;
  L(int a, int b, int c) : M(a, b), l(c) {}
};

// The EMPTY droppy base, materialized as a true zero-field struct.
struct Shape {
  ~Shape() { trace_drop_Shape(); }
  Shape() = default;
  Shape(const Shape &) = delete;
  Shape &operator=(const Shape &) = delete;
  void trace_drop_Shape() const noexcept { std::println("~Shape"); }
};
struct Circle : Shape {
  int r;
  explicit Circle(int v) : r(v) {}
};

// Sole-virtual-destructor class as a VALUE.
struct V {
  int id;
  explicit V(int i) : id(i) {}
  virtual ~V() { trace_drop_V(); }
  V(const V &) = delete;
  V &operator=(const V &) = delete;
  void trace_drop_V() const noexcept { std::println("~V {}", id); }
};

int use(int n) {
  D d(n, n + 1);
  E e(n, n + 2);
  L l(n, n + 3, n + 4);
  Circle c(n);
  V v(n);
  return d.y + e.z + l.l + c.r + v.id;
}

// The classes that DO declare a destructor carry a drop_impl func...

// ...and the merely-inheriting ones carry NONE: their `~B` runs through
// Rust's field-drop glue, exactly once.

// The emitted Rust: the transitive attr's one observable is the derive
// list -- Copy is SUPPRESSED on every class in a droppy chain (a plain
// class keeps (Clone, Copy, Default)), and the merely-inheriting classes
// get NO `impl Drop`.
