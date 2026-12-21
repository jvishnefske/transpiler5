#include <alloca.h>
int *f(void) {
  int *p = (int *)alloca(4 * sizeof(int));
  p[0] = 1;
  return p;
}
