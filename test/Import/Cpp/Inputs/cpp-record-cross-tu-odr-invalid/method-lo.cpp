#include <print>
struct m {
  int v;
  int get() const { return v; }
};
int use_l(int x) {
  m a;
  a.v = x + 6;
  std::println("L {}", a.get());
  return a.get();
}
