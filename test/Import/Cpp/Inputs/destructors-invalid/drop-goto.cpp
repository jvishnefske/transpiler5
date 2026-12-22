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
  S a;
  a.id = n;
  if (n > 0)
    goto out;
  std::println("mid {}", a.id);
out:
  return 0;
}
