// ONE `end` REBOUND ACROSS TWO ARGUMENTS (the 006_static_alias shape).
// This is why the selector is a cell rather than a static fact: the second
// call overwrites it, and both `end == argv[k]` tests have to follow.
#include <stdio.h>
#include <stdlib.h>
int main(int argc, char **argv) {
  char *end;
  int k = argc - 2;
  long a = strtol(argv[k], &end, 10);
  int first = end == argv[k];
  long b = strtol(argv[k + 1], &end, 10);
  int second = end == argv[k + 1];
  printf("%ld %ld %d %d\n", a, b, first, second);
  return 0;
}
