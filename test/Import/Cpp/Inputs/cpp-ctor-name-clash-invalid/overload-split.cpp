#include <print>
struct S {
  int v;
  explicit S(int i) : v(i) {}
  explicit S(double d) : v(static_cast<int>(d)) {}
  void ctor() {
    v += 1;
    std::println("manual {}", v);
  }
};
int use(void) {
  S s(1);
  s.ctor();
  return s.v;
}
