#include <print>
struct C {
  int v;
  ~C() { std::println("dtor C {}", v); }
};
int use_droppy(int x) {
  C d;
  d.v = x + 1;
  std::println("droppy {}", d.v);
  return d.v;
}
