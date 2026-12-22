// REQUIRES: cargo
// W2.26: polymorphic RAII, value-only subset -- transitive drop through
// inheritance chains, end to end. THE oracle for the wave: the emitted
// crate's stdout is diffed byte for byte against a `clang++ -std=c++23`
// build of the identical source. Destructors printf(), so DROP ORDER is
// directly observable -- and drop order is the entire claim: a
// merely-inheriting derived class emits NO `impl Drop` of its own, and
// `~Base` must still run exactly once, at the same program point as C++,
// through Rust's field-drop glue alone. A compile-clean cargo build
// cannot see any of that.
//
// Covered, all inside the admitted subset (see
// test/Import/Cpp/inheritance-drop-invalid.cpp for what stays rejected):
// a ONE-LEVEL merely-inheriting derived class (`~B` once, after the
// body); a THREE-LEVEL chain whose only destructor is at the ROOT under
// a dtor-less middle and leaf (`~A` once -- the transitive predicate must
// recurse the whole chain); a derived class WITH its own destructor
// (`~E` then `~B`: Rust runs the drop body then the fields, which is
// exactly C++'s derived-body-then-base order); a MIXED chain with a
// droppy middle over a droppy root under a dtor-less leaf (`~M` then
// `~A`); the EMPTY droppy base materialized as a zero-field struct
// (`~Shape` exactly once -- the base whose destructor was LOST outright
// under the old empty-base skip); and a class whose sole virtual member
// is its destructor, held as a value (`~V`).
//
// Every value derives from argc and objects live at FUNCTION scope only
// (a bare block is itself a rejection), so no constant folding can
// pre-compute the answers and hide a miscompile behind a compile-clean
// crate.
// RUN: emitrust-cc --emit=crate %s -o %t.crate --build
// RUN: clang++ -std=c++23 %s -o %t.native
// RUN: %t.native > %t.native.out
// RUN: %t.crate/target/release/cpp_inheritance_drop > %t.rust.out
// RUN: diff %t.native.out %t.rust.out

#include <print>

// std::println may throw and a destructor must not: the line goes
// through a noexcept function.
static void b_dtor_line(int a0) noexcept { std::println("~B {}", a0); }
struct B {
  B(const B &) = delete;
  B &operator=(const B &) = delete;
  int x;
  explicit B(int v) : x(v) { std::println("ctor B {}", x); }
  int get() const { return x; }
  ~B() { b_dtor_line(x); }
};

// One level, merely inheriting: no ~D, so only the base's drop runs.
struct D : B {
  int y;
  D(int a, int b) : B(a), y(b) { std::println("ctor D {}", y); }
  int sum() const { return get() + y; }
};

// std::println may throw and a destructor must not: the line goes
// through a noexcept function.
static void e_dtor_line(int a0) noexcept { std::println("~E {}", a0); }

// Derived WITH its own destructor: body first, then the base field.
struct E : B {
  E(const E &) = delete;
  E &operator=(const E &) = delete;
  int z;
  E(int a, int b) : B(a), z(b) { std::println("ctor E {}", z); }
  ~E() { e_dtor_line(z); }
};

// std::println may throw and a destructor must not: the line goes
// through a noexcept function.
static void a_dtor_line(int a0) noexcept { std::println("~A {}", a0); }

// Three levels, the ONLY destructor at the root.
struct A {
  A(const A &) = delete;
  A &operator=(const A &) = delete;
  int a;
  explicit A(int v) : a(v) { std::println("ctor A {}", a); }
  ~A() { a_dtor_line(a); }
};
struct Mid : A {
  int m;
  Mid(int v, int w) : A(v), m(w) {}
};
struct Leaf : Mid {
  int l;
  Leaf(int v, int w, int u) : Mid(v, w), l(u) {}
};

// std::println may throw and a destructor must not: the line goes
// through a noexcept function.
static void midd_dtor_line(int a0) noexcept { std::println("~M {}", a0); }

// Mixed chain: a droppy middle over the droppy root, dtor-less leaf.
struct MidD : A {
  MidD(const MidD &) = delete;
  MidD &operator=(const MidD &) = delete;
  int m;
  MidD(int v, int w) : A(v), m(w) {}
  ~MidD() { midd_dtor_line(m); }
};
struct LeafM : MidD {
  int l;
  LeafM(int v, int w, int u) : MidD(v, w), l(u) {}
};

// std::println may throw and a destructor must not: the line goes
// through a noexcept function.
static void shape_dtor_line() noexcept { std::println("~Shape"); }

// The empty droppy base, materialized.
struct Shape {
  Shape(const Shape &) = delete;
  Shape() = default;
  Shape &operator=(const Shape &) = delete;
  ~Shape() { shape_dtor_line(); }
};
struct Circle : Shape {
  int r;
  explicit Circle(int v) : r(v) { std::println("ctor Circle {}", r); }
};

// std::println may throw and a destructor must not: the line goes
// through a noexcept function.
static void v_dtor_line(int a0) noexcept { std::println("~V {}", a0); }

// Sole-virtual-destructor class as a value.
struct V {
  V(const V &) = delete;
  V &operator=(const V &) = delete;
  int id;
  explicit V(int i) : id(i) { std::println("ctor V {}", id); }
  virtual ~V() { v_dtor_line(id); }
};

static int one_level(int n) {
  D d(n, n + 1);
  std::println("body D {}", d.sum());
  return d.y;
}

static int own_dtor(int n) {
  E e(n + 2, n + 3);
  std::println("body E {}", e.z);
  return e.z;
}

static int three_level(int n) {
  Leaf l(n + 4, n + 5, n + 6);
  std::println("body Leaf {}", l.l);
  return l.l;
}

static int mixed(int n) {
  LeafM t(n + 7, n + 8, n + 9);
  std::println("body LeafM {}", t.l);
  return t.l;
}

static int empty_base(int n) {
  Circle c(n + 10);
  std::println("body Circle {}", c.r);
  return c.r;
}

static int virt(int n) {
  V v(n + 11);
  std::println("body V {}", v.id);
  return v.id;
}

// Two droppy-chain locals in ONE scope: reverse declaration order across
// classes from different chains.
static int interleaved(int n) {
  D d(n + 12, n + 13);
  E e(n + 14, n + 15);
  std::println("body interleaved {}", d.y + e.z);
  return d.y + e.z;
}

int main(int argc, char **argv) {
  int s = one_level(argc);
  s += own_dtor(argc);
  s += three_level(argc);
  s += mixed(argc);
  s += empty_base(argc);
  s += virt(argc);
  s += interleaved(argc);
  std::println("sum {}", s);
  return 0;
}
