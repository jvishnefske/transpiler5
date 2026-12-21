#include <stdlib.h>
static int first(const char *b) { return b[0]; }
int f(void) {
  char *p = (char *)malloc(8);
  p[0] = 7;
  return first(p);
}
