#include <stdlib.h>
#include <string.h>
int f(void) {
  int *p = (int *)malloc(8);
  memset(p, 0, 8);
  int result = p[0];
  free(p);
  return result;
}
