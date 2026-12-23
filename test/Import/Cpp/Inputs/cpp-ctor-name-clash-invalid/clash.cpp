#include <print>
struct S {
  int v = 1;
  S() { std::println("constructed"); }
  void ctor() {
    v += 1;
    std::println("manual {}", v);
  }
};
int use(void) {
  S s;
  s.ctor();
  return s.v;
}
