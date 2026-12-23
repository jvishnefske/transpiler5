#include <print>
struct B {
  int x;
  explicit B(int v) : x(v) {}
  ~B() { trace_drop_B(); }
  B(const B &o) : x(o.x) { std::println("copy B {}", x); }
  B &operator=(const B &) = delete;
  void trace_drop_B() const noexcept { std::println("~B {}", x); }
};
struct D : B {
  int y;
  explicit D(int v) : B(v), y(v) {}
};
int takes(D d) { return d.y; }
int use(int n) {
  D d(n);
  return takes(d);
}
