#include <stdlib.h>
static int head(const int *b) { return b[0]; }
int f(void) {
  int *p = (int *)malloc(8);
  p[0] = 7;
  int result = head(p);
  free(p);
  return result;
}
