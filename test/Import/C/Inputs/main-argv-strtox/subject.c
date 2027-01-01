#include <stdio.h>
#include <stdlib.h>

int main(int argc, char **argv) {
  char *end;
  // The admitted signature still carries the argv table (C99-43 C3's seat);
  // rung 3 only widened WHICH uses keep it.
  // Two i64 cells for `end`: the argv argument selector and the byte
  // cursor (point 2). They are distinct allocas.

  // A NON-CONSTANT index (point 3), borrowed once and adapted into the
  // ordinary char-region slice (point 1).
  long v = strtol(argv[argc - 1], &end, 10);
  // The SAME two helpers a local char array gets -- no argv-specific
  // conversion exists (point 1).
  // The endptr write stores BOTH halves of the answer: which argument was
  // parsed, and how far into it the scan got (point 2).

  // C's no-conversion predicate is the PAIR test, never the cursor alone.
  if (end == argv[argc - 1])
    return 1;
  printf("%ld\n", v);
  return 0;
}
