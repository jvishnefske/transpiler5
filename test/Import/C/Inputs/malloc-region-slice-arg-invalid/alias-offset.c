#include <stdlib.h>
static int g(const char *a, const char *b) { return a[0] + b[0]; }
int f(void) {
  char *p = (char *)malloc(8);
  p[0] = 3;
  p[1] = 4;
  int r = g(p, p + 1);
  free(p);
  return r;
}
