#include <stdlib.h>
static int g(const char *a, const char *b) { return a[0] + b[0]; }
int f(void) {
  char *p = (char *)malloc(8);
  char *r = (char *)malloc(8);
  p[0] = 3;
  r[0] = 4;
  int result = g(p, r);
  free(p);
  free(r);
  return result;
}
