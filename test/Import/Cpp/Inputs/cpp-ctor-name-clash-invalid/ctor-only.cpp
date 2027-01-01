#include <print>
struct S {
  int v;
  void ctor() {
    v += 1;
    std::println("manual {}", v);
  }
};
int use(void) {
  S s;
  s.v = 1;
  s.ctor();
  return s.v;
}
