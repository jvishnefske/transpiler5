#include <print>
struct B {
  int x = 0;
  B() = default;
  ~B() { trace_drop_B(); }
  B(const B &) = delete;
  B &operator=(const B &) = delete;
  void trace_drop_B() const noexcept { std::println("~B {}", x); }
};
struct D : B {
  int y = 0;
  D() = default;
};
int use(int n) {
  D a[2];
  a[0].y = n;
  return a[0].y;
}
