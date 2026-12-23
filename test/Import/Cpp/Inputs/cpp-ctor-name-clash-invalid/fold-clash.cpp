#include <print>
struct S {
  int v;
  explicit S(int i) : v(i) {}
  void Ctor() {
    v += 1;
    std::println("manual {}", v);
  }
};
int use(void) {
  S s(1);
  s.Ctor();
  return s.v;
}
