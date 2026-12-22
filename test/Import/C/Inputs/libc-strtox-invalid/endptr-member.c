// Reaches the strto* lowering: `&s.e` is not a null pointer constant, so
// the new refusal fires -- at the ARGUMENT's location, because that is
// where rung 2's work starts, not at the call's.
#include <stdio.h>
#include <stdlib.h>
struct S {
  char *e;
};
int main(void) {
  char buf[8] = "42x";
  struct S s;
  long v = strtol(buf, &s.e, 10);
  printf("%ld\n", v);
  return 0;
}
