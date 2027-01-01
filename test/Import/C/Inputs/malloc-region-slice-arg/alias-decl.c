#include <stdlib.h>
int f(void) {
  char *p = (char *)malloc(8);
  p[3] = 9;
  const char *q = p + 3;
  int result = q[0];
  free(p);
  return result;
}
