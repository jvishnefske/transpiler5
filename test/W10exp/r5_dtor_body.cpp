#include <cstdio>
struct A {
  int v = 0;
  A() = default;
  A(const A &o) : v(o.v + 1) {}
  A &operator=(const A &o) = delete;
};
int useA() {
  A a;
  A b(a);
  return b.v;
}
