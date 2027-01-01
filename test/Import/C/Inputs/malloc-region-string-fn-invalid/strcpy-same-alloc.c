#include <stdlib.h>
#include <string.h>
int f(void) {
  char *p = (char *)malloc(8);
  strcpy(p, p);
  return p[0];
}
