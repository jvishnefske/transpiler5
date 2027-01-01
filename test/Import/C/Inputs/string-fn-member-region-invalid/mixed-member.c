#include <string.h>
struct C { unsigned char b[8]; char name[8]; unsigned int n; };
void f(struct C *c) {
  memcpy(c->b, c->name, 8);
}
int main(void) {
  struct C c;
  c.name[0] = 'x';
  f(&c);
  return (int)(c.b[0] & 1u);
}
