// RUN: not emitrust-import-c %s 2>&1 | FileCheck %s

// W4.2e Part A: realloc has no representation in the fixed-backing model
// (the synthesized backing array cannot resize), so it is rejected located.
#include <stdlib.h>
int f(void) {
  int *p = malloc(4 * sizeof(int));
  p[0] = 1;
  int *grown = realloc(p, 8 * sizeof(int));
  if (grown == NULL) {
    free(p);
    return -1;
  }
  int r = grown[0];
  free(grown);
  return r;
}
// CHECK: error: unsupported: realloc is not part of the supported allocation model
