// A NULLABLE `end` (the region sees the null constant, so the pointer
// carries a CTS-P8 flag cell) takes a definite `true` after the call: C
// 7.22.1.4p7 stores a pointer INTO the subject string and never a null
// pointer, so the caller's `if (end)` folds to the answer C guarantees
// rather than to whatever the flag happened to hold.
#include <stdio.h>
#include <stdlib.h>
int main(void) {
  char buf[8] = "42x";
  char *end = NULL;
  long v = strtol(buf, &end, 10);
  if (end) {
    printf("%ld %d\n", v, (int)*end);
  }
  return 0;
}
