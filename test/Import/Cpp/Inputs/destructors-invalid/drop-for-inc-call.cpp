#include <print>
static int bump(int i) { std::println("inc {}", i); return i + 1; }
struct S {
  int id;
  ~S() { trace_drop_S(); }
  void trace_drop_S() const noexcept { std::println("dtor {}", id); }
  S() = default;
  S(const S &) = delete;
  S &operator=(const S &) = delete;
};
int use(void) {
  for (int i = 0; i < 2; i = bump(i)) {
    S c;
    c.id = i;
  }
  return 0;
}
