#include <alloca.h>
int f(void) {
  int *p = (int *)alloca(0);
  p[0] = 1;
  return p[0];
}
