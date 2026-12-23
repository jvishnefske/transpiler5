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
  static S s;
  s.id = 1;
  return s.id;
}
