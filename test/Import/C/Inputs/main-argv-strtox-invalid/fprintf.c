#include <stdio.h>
#include <stdlib.h>
int main(int argc, char **argv) {
  char *end;
  strtol(argv[1], &end, 10);
  fprintf(stderr, "bad: %s\n", argv[1]);
  return 1;
}
