#include <print>
// std::println may throw and a destructor must not: the line goes
// through a noexcept function.
static void c_dtor_line(int a0) noexcept { std::println("dtor C {}", a0); }
struct C {
  int v;
  C() = default;
  C(const C &) = delete;
  C &operator=(const C &) = delete;
  ~C() { c_dtor_line(v); }
};
int use_droppy(int x) {
  C d;
  d.v = x + 1;
  std::println("droppy {}", d.v);
  return d.v;
}
