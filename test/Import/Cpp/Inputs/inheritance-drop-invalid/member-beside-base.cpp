#include <print>
struct B {
  int x;
  explicit B(int v) : x(v) {}
  ~B() { trace_drop_B(); }
  B(const B &) = delete;
  B &operator=(const B &) = delete;
  void trace_drop_B() const noexcept { std::println("~B {}", x); }
};
struct Mem {
  int m;
  explicit Mem(int v) : m(v) {}
  ~Mem() { trace_drop_Mem(); }
  Mem(const Mem &) = delete;
  Mem &operator=(const Mem &) = delete;
  void trace_drop_Mem() const noexcept { std::println("~M {}", m); }
};
struct D : B {
  Mem m;
  explicit D(int v) : B(v), m(v) {}
  ~D() { trace_drop_D(); }
  D(const D &) = delete;
  D &operator=(const D &) = delete;
  void trace_drop_D() const noexcept { std::println("~D"); }
};
int use(int n) { D d(n); return d.m.m; }
