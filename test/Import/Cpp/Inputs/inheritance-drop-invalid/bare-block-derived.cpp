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
int use(int n) {
  int r = 0;
  {
    D d(n);
    r = d.y;
  }
  return r;
}
