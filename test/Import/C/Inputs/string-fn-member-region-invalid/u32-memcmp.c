#include <string.h>
struct C { unsigned int a[8]; unsigned int b[8]; unsigned int n; };
int f(const struct C *c) {
  return memcmp(c->a, c->b, 32);
}
int main(void) {
  struct C c;
  c.a[0] = 1u;
  c.b[0] = 2u;
  return f(&c) & 1;
}
