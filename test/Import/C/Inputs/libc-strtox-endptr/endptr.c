#include <stdio.h>
#include <stdlib.h>

int main(void) {
  char buf[8] = "42x";
  char *end;

  // The region is borrowed ONCE and both calls share it: the value and
  // the cursor are two reads of the same subject string.
  long a = strtol(buf, &end, 10);
  // The absolute cursor is argument 0's cursor plus the helper's answer
  // (point 4 above), stored straight into `end`'s own cell.

  // `end == buf` is C's no-conversion predicate, and it is a CURSOR
  // COMPARISON here -- no pointer identity is involved, because there is
  // no pointer.
  if (end == buf) {
    printf("none\n");
  }
  // Both spellings of the byte AT the cursor subscript the same region at
  // the same cell.
  printf("%ld %d %d\n", a, (int)*end, (int)end[0]);
  return 0;
}
