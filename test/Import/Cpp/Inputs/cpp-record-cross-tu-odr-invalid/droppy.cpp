#include <print>
struct C {
  int v;
  ~C() { trace_drop_C(); }
  void trace_drop_C() const noexcept { std::println("dtor C {}", v); }
  C() = default;
  C(const C &) = delete;
  C &operator=(const C &) = delete;
};
int use_droppy(int x) {
  C d;
  d.v = x + 1;
  std::println("droppy {}", d.v);
  return d.v;
}
