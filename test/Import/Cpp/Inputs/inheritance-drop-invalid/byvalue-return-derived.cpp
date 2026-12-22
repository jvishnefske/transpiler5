#include <print>
struct B {
  int x;
  explicit B(int v) : x(v) {}
  ~B() { trace_drop_B(); }
  B(const B &) = delete;
  B &operator=(const B &) = delete;
  void trace_drop_B() const noexcept { std::println("~B {}", x); }
};
struct D : B {
  int y;
  explicit D(int v) : B(v), y(v) {}
};
D make(int n) { return D(n); }
int use(int n) { return make(n).y; }
