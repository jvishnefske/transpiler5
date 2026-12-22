// An argv argument is not a modeled C object, so a region that also binds
// one has no single representation. Refused rather than approximated.
#include <stdio.h>
#include <stdlib.h>
int main(int argc, char **argv) {
  char buf[4] = "a";
  char *end = buf;
  strtol(argv[1], &end, 10);
  return end == argv[1];
}
