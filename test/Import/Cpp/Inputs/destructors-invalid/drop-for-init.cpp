#include <print>
struct S {
  int id = 0;
  ~S() { trace_drop_S(); }
  void trace_drop_S() const noexcept { std::println("dtor {}", id); }
  S() = default;
  S(const S &) = delete;
  S &operator=(const S &) = delete;
};
int use(void) {
  for (S k; k.id < 2; k.id = k.id + 1)
    std::println("iter {}", k.id);
  return 0;
}
