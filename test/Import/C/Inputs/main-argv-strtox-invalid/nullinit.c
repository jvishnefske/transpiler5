// The argv decomposition has no null state (no CTS-P8 flag cell), so a
// null binding is refused at the binding rather than silently dropped.
#include <stdio.h>
#include <stdlib.h>
int main(int argc, char **argv) {
  char *end = 0;
  strtol(argv[1], &end, 10);
  return end == argv[1];
}
