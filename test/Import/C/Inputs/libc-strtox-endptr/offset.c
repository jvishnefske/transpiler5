// Point 4: the parsed string starts PART-WAY into its region, so the
// stored cursor must be the argument's cursor plus the helper's answer.
// A lowering that stored the helper's answer alone would print 2 here
// where C prints 4, and no compile-time check could see it.
#include <stdio.h>
#include <stdlib.h>
int main(void) {
  char buf[16] = "xx42y";
  char *p = buf + 2;
  char *end;
  long v = strtol(p, &end, 10);
  printf("%ld %ld\n", v, (long)(end - buf));
  return 0;
}
