#include <stdlib.h>
static int g(const char *b) { return b[0]; }
int f(int n) {
  char *p = (char *)malloc(8);
  p[0] = 3;
  return g(p + (n & 1));
}
