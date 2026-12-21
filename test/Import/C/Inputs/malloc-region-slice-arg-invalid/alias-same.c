#include <stdlib.h>
static int g(const char *a, const char *b) { return a[0] + b[0]; }
int f(void) {
  char *p = (char *)malloc(8);
  p[0] = 3;
  int result = g(p, p);
  free(p);
  return result;
}
