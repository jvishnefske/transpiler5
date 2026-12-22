#include <print>
struct S {
  int id;
  ~S() { trace_drop_S(); }
  void trace_drop_S() const noexcept { std::println("dtor {}", id); }
  S() = default;
  S(const S &) = delete;
  S &operator=(const S &) = delete;
};
int use(int n) {
  switch (n) {
  case 1: {
    S b;
    b.id = 11;
    break;
  }
  case 2:
    return 2;
  default:
    break;
  }
  return 0;
}
