#include <stdlib.h>
static const char *walk(const char *b) { return b + 1; }
int f(void) {
  char *p = (char *)malloc(8);
  p[0] = 3;
  p[1] = 9;
  const char *z = walk(p);
  int result = z[0];
  free(p);
  return result;
}
