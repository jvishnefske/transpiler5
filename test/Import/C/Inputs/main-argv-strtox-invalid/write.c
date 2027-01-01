// argv's storage is borrowed SHARED (`&[Vec<i8>]`); a write through it has
// no representation at all and is refused at the write site.
#include <stdio.h>
#include <stdlib.h>
int main(int argc, char **argv) {
  char *end;
  strtol(argv[1], &end, 10);
  *end = 0;
  return 0;
}
