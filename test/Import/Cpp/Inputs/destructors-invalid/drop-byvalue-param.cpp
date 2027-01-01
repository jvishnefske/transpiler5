#include <print>
struct S {
  int id;
  ~S() { trace_drop_S(); }
  void trace_drop_S() const noexcept { std::println("dtor {}", id); }
  S() = default;
  S(const S &o) : id(o.id) { std::println("copy {}", id); }
  S &operator=(const S &) = delete;
};
int take(S s) { return s.id; }
int use(void) {
  S a;
  a.id = 1;
  return take(a);
}
