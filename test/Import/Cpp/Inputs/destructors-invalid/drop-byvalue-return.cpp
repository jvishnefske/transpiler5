#include <print>
struct S {
  int id;
  explicit S(int v) : id(v) {}
  ~S() { trace_drop_S(); }
  void trace_drop_S() const noexcept { std::println("dtor {}", id); }
  S(const S &) = delete;
  S &operator=(const S &) = delete;
};
S make(int v) { return S(v); }
int use(void) { return make(3).id; }
