#include <stdlib.h>
static int g(const char *a, const char *b, const char *c) {
  return a[0] + b[0] + c[0];
}
int f(void) {
  char w[8];
  char *p = (char *)malloc(8);
  w[0] = 1;
  p[0] = 2;
  int result = g(w, p, p);
  free(p);
  return result;
}
