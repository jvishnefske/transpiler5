// A NULL endptr over an argv subject (rung 1's admission, form 6 of the
// argv use survey) needs no cell at all: there is no second answer to
// store, so only the value helper is emitted.
#include <stdio.h>
#include <stdlib.h>
int main(int argc, char **argv) {
  printf("%ld\n", strtol(argv[argc - 1], (char **)0, 10));
  return 0;
}
