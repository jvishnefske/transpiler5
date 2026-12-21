#include <stdlib.h>
static void fill(char *b) { b[0] = 3; }
int f(void) {
  char *p = (char *)malloc(8);
  fill(p);
  return p[0];
}
