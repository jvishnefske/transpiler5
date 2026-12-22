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
  static D s;
  s.y += n;
  return s.y;
}
