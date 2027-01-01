#include <print>
struct d {
  int v;
  ~d() { trace_drop_d(); }
  void trace_drop_d() const noexcept { std::println("bye lower {}", v); }
  d() = default;
  d(const d &) = delete;
  d &operator=(const d &) = delete;
};
int use_dl(int x) {
  d a;
  a.v = x + 6;
  return a.v;
}
