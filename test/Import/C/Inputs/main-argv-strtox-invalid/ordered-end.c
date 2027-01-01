// Form B of the ordered comparison: NEITHER operand mentions argv, so the
// program IS admitted and the refusal has to come from the comparison
// lowering. C defines ordered comparison only within one object and which
// argv argument each side walks is a runtime fact, so there is nothing to
// compare against.
#include <stdio.h>
#include <stdlib.h>
int main(int argc, char **argv) {
  char *e1;
  char *e2;
  strtol(argv[1], &e1, 10);
  strtol(argv[1], &e2, 10);
  return e1 < e2;
}
