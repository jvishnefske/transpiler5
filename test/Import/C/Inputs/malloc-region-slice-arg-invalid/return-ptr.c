#include <stdlib.h>
static const char *walk(const char *b) { return b + 1; }
int f(void) {
  char *p = (char *)malloc(8);
  p[0] = 3;
  p[1] = 9;
  const char *z = walk(p);
  return z[0];
}
