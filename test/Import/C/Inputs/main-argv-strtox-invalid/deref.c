// Reading the byte AT the endptr is representable (`argv[i][cursor]`) and
// is deliberately NOT admitted this rung. It must reject with ITS OWN
// reason and never fall into the only-ever-null rejection an argv-rooted
// pointer would otherwise match (it is base-less exactly like one).
#include <stdio.h>
#include <stdlib.h>
int main(int argc, char **argv) {
  char *end;
  strtol(argv[1], &end, 10);
  return *end;
}
