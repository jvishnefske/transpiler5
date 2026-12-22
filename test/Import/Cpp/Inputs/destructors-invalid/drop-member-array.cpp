#include <print>
struct Inner {
  int id;
  ~Inner() { trace_drop_Inner(); }
  void trace_drop_Inner() const noexcept { std::println("dtor {}", id); }
  Inner() = default;
  Inner(const Inner &) = delete;
  Inner &operator=(const Inner &) = delete;
};
struct Outer {
  int n;
  Inner in[2];
};
int use(void) {
  Outer o;
  o.n = 1;
  return o.n;
}
