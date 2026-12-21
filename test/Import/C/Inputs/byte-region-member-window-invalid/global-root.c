#include <string.h>
typedef unsigned char u8;
struct B { u8 a[8]; u8 b[8]; };
static struct B g;
int main(void) {
  memset(g.a, 0, 8);
  return (int)(g.a[0] & 1u);
}
