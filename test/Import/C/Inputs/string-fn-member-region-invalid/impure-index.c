#include <string.h>
struct C { unsigned char V[16]; unsigned int n; };
static unsigned int g(void) { static unsigned int i; return i++; }
void f(struct C *c) {
  memset(&c->V[g()], 0, 4);
}
int main(void) {
  struct C c;
  f(&c);
  return (int)(c.V[0] & 1u);
}
