#include <stdlib.h>
static int g(const char *a, const char *b) { return a[0] + b[0]; }
int f(void) {
  char *p = (char *)malloc(8);
  char *q = p;
  p[0] = 3;
  return g(p, q);
}
