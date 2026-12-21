// RUNG 2'S OWN NEW REFUSAL, and the one a reader is most likely to think
// is already handled. `end` here walks `other`, not `buf`: the cursor the
// callee hands back is an offset into the PARSED string's region, and
// storing it into a cursor over a different object would silently make
// `end` designate the wrong bytes -- `*end` would read `other[2]`. There
// is no representation for a pointer that changes region mid-function
// outside the CTS-P7 multi-base model, so this refuses at the call. Its
// wording carries the `strtox-endptr` census needle (verified by calling
// `classify_blocker`, not by reading it).
#include <stdio.h>
#include <stdlib.h>
int main(void) {
  char buf[8] = "42x";
  char other[8] = "7";
  char *end = other;
  long v = strtol(buf, &end, 10);
  printf("%ld %ld\n", v, (long)(end - buf));
  return 0;
}
