#include <alloca.h>
int f(void) {
  int *p = (int *)alloca(65537 * sizeof(int));
  p[0] = 1;
  return p[0];
}
