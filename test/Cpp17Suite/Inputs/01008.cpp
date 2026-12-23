// Cpp17Suite 01008: polymorphic RAII, value-only subset (W2.26) -- a base
// class with a destructor under derived classes WITH and WITHOUT their
// own, at one, two and three levels. Deterministic stdout that makes the
// transitive drop observable: a merely-inheriting derived class emits no
// `impl Drop` of its own, so `~Base` printing exactly once, at C++'s
// program point, is carried entirely by Rust's field-drop glue; a derived
// destructor printing BEFORE its base's pins the derived-body-then-base
// order; and the empty droppy base pins the ~Shape line the old
// empty-base skip used to lose outright.
#include <print>

struct Base {
  int x;
  explicit Base(int v) : x(v) { std::println("ctor Base {}", x); }
  Base(const Base &) = delete;
  Base &operator=(const Base &) = delete;
  Base(Base &&) = delete;
  Base &operator=(Base &&) = delete;
  int get() const { return x; }
  ~Base() { trace_drop_Base(); }
  void trace_drop_Base() const noexcept { std::println("~Base {}", x); }
};

// No destructor of its own: only ~Base runs, once.
struct Plain : Base {
  int y;
  Plain(int a, int b) : Base(a), y(b) {}
  int sum() const { return get() + y; }
};

// Its own destructor: body first, then the base subobject.
struct Loud : Base {
  int z;
  Loud(int a, int b) : Base(a), z(b) {}
  Loud(const Loud &) = delete;
  Loud &operator=(const Loud &) = delete;
  Loud(Loud &&) = delete;
  Loud &operator=(Loud &&) = delete;
  ~Loud() { trace_drop_Loud(); }
  void trace_drop_Loud() const noexcept { std::println("~Loud {}", z); }
};

// Three levels, destructors at the root and the middle only.
struct Mid : Base {
  int m;
  Mid(int a, int b) : Base(a), m(b) {}
  Mid(const Mid &) = delete;
  Mid &operator=(const Mid &) = delete;
  Mid(Mid &&) = delete;
  Mid &operator=(Mid &&) = delete;
  ~Mid() { trace_drop_Mid(); }
  void trace_drop_Mid() const noexcept { std::println("~Mid {}", m); }
};
struct Leaf : Mid {
  int l;
  Leaf(int a, int b, int c) : Mid(a, b), l(c) {}
};

// The empty droppy base.
struct Shape {
  Shape() = default;
  Shape(const Shape &) = delete;
  Shape &operator=(const Shape &) = delete;
  Shape(Shape &&) = delete;
  Shape &operator=(Shape &&) = delete;
  ~Shape() { trace_drop_Shape(); }
  void trace_drop_Shape() const noexcept { std::println("~Shape"); }
};
struct Circle : Shape {
  int r;
  explicit Circle(int v) : r(v) {}
};

static int plain_scope(int n) {
  Plain p(n, n + 1);
  std::println("plain body {}", p.sum());
  return p.y;
}

static int loud_scope(int n) {
  Loud q(n + 2, n + 3);
  std::println("loud body {}", q.z);
  return q.z;
}

static int leaf_scope(int n) {
  Leaf f(n + 4, n + 5, n + 6);
  std::println("leaf body {}", f.l);
  return f.l;
}

static int circle_scope(int n) {
  Circle c(n + 7);
  std::println("circle body {}", c.r);
  return c.r;
}

int main() {
  int s = plain_scope(1);
  s += loud_scope(2);
  s += leaf_scope(3);
  s += circle_scope(4);
  std::println("sum={}", s);
  return 0;
}
