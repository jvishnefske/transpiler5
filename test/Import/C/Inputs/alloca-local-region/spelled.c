// The literal `alloca` identifier, from a declaration the preprocessor never
// turns into `__builtin_alloca`, decomposes identically -- and emits no call
// to any `alloca` symbol.
#include <myalloca.h>

int spelled_alloca(void) {
  int *p = (int *)alloca(4 * sizeof(int));
  p[2] = 9;
  return p[2];
}
