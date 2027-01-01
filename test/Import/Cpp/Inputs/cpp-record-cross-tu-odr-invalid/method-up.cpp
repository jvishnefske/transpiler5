#include <print>
struct M {
  int v;
  int get() const { return v + 100; }
};
int use_u(int x) {
  M a;
  a.v = x;
  std::println("U {}", a.get());
  return a.get();
}
