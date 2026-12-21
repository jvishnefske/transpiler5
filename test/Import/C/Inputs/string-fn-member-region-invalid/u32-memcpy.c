#include <string.h>
struct C { unsigned int a[8]; unsigned int b[8]; unsigned int n; };
void f(struct C *c) {
  memcpy(c->a, c->b, 32);
}
int main(void) {
  struct C c;
  c.b[0] = 5u;
  f(&c);
  return (int)(c.a[0] & 1u);
}
