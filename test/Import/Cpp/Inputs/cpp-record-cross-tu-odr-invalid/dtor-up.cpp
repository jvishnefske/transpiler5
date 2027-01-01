#include <print>
struct D {
  int v;
  ~D() { trace_drop_D(); }
  void trace_drop_D() const noexcept { std::println("bye UPPER {}", v); }
  D() = default;
  D(const D &) = delete;
  D &operator=(const D &) = delete;
};
int use_du(int x) {
  D a;
  a.v = x;
  return a.v;
}
