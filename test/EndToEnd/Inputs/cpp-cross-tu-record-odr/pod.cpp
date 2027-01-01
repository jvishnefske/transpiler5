#include <print>
struct c {
  int v;
};
int use_pod(int x) {
  struct c p;
  p.v = x + 5;
  std::println("pod {}", p.v);
  return p.v;
}
