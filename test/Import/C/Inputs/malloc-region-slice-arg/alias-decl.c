#include <stdlib.h>
int f(void) {
  char *p = (char *)malloc(8);
  p[3] = 9;
  char *q = p + 3;
  return q[0];
}
