#include <stdlib.h>
static int g(const char *a, const char *b) { return a[0] + b[0]; }
int f(void) {
  char q[8];
  char *p = (char *)malloc(8);
  q[0] = 1;
  p[0] = 2;
  int result = g(q, p);
  free(p);
  return result;
}
