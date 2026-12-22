#include <print>
struct S {
  int id;
  ~S() { trace_drop_S(); }
  void trace_drop_S() const noexcept { std::println("dtor {}", id); }
  S() = default;
  S(const S &) = delete;
  S &operator=(const S &) = delete;
};
int use(void) {
  S a[3];
  a[0].id = 1;
  return a[0].id;
}
