#include <stdlib.h>
#include <string.h>
int f(void) {
  int *p = (int *)malloc(8);
  memset(p, 0, 8);
  return p[0];
}
