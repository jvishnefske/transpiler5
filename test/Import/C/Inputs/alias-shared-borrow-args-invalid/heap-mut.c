#include <stdlib.h>
typedef unsigned char u8;
static int f(u8 *a, const u8 *b) { a[0] = 1; return a[0] + b[0]; }
int run(void) {
  u8 *h = (u8 *)malloc(64);
  h[0] = 3;
  h[4] = 5;
  int r = f(h, h + 4);
  free(h);
  return r;
}
