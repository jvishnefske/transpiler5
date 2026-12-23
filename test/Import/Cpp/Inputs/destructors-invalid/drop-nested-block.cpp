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
  {
    S b;
    b.id = 11;
  }
  std::println("after inner");
  return 0;
}
