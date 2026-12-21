#include <alloca.h>
int f(int n) {
  int *p = (int *)alloca(n * sizeof(int));
  p[0] = 1;
  return p[0];
}
