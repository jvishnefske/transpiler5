#include <stdlib.h>
static void fill(char *b) { b[0] = 3; }
int f(void) {
  char *p = (char *)malloc(8);
  fill(p);
  int result = p[0];
  free(p);
  return result;
}
