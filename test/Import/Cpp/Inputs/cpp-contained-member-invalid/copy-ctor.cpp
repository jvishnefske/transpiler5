#include <print>
// A resetting copy: the copy takes 99 times the source's value and puts
// the source back to 1, through the non-const reference.
struct P {
  int v = 1;
  P() = default;
  P(P &o) : v(o.v * 99) { o.v = 1; }
  P &operator=(const P &o) {
    v = o.v + 1;
    return *this;
  }
  ~P() { v = 0; }
};
int main() {
  P a;
  P b = a;
  std::println("{} {}", a.v, b.v);
  return 0;
}
