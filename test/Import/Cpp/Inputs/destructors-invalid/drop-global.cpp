#include <print>
struct S {
  int id;
  ~S() { trace_drop_S(); }
  void trace_drop_S() const noexcept { std::println("dtor {}", id); }
  S() = default;
  S(const S &) = delete;
  S &operator=(const S &) = delete;
};
S g;
int use(void) {
  g.id = 1;
  return g.id;
}
