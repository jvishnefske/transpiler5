// A GLOBAL `char *end` has no decomposed cursor CELL to write -- a
// pointer-typed global's cursor is a module-level `emitrust.global`
// (CTS-P4) and its address escaping the region model is the refusal that
// has always covered it. Unchanged by rung 2, which widened the LOCAL
// shape only, and pinned here so the two are visibly different frontiers
// rather than one that half-works.
#include <stdio.h>
#include <stdlib.h>
char *end;
int main(void) {
  char buf[8] = "42x";
  long v = strtol(buf, &end, 10);
  printf("%ld %c\n", v, *end);
  return 0;
}
