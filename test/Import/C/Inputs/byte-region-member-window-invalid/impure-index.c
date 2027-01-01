#include <string.h>
typedef unsigned char u8;
struct B { u8 a[8]; u8 b[8]; };
static unsigned bump(void) { static unsigned k; return k++; }
void f(struct B *c) {
  memset(&c->a[bump()], 0, 2);
}
