#include <stdlib.h>
#include <string.h>
int f(void) {
  char *p = (char *)malloc(8);
  memcpy(p, p + 1, 2);
  return p[0];
}
