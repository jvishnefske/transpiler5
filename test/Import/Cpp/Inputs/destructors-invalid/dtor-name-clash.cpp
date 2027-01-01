#include <print>
struct S {
  int id;
  void dtor() { std::println("manual {}", id); }
  ~S() { trace_drop_S(); }
  void trace_drop_S() const noexcept { std::println("dtor {}", id); }
  S() = default;
  S(const S &) = delete;
  S &operator=(const S &) = delete;
};
int use(void) {
  S s;
  s.id = 1;
  s.dtor();
  return s.id;
}
