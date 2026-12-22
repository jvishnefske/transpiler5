#include <stdio.h>
#include <stdlib.h>
int main(int argc, char **argv) {
  char *end;
  strtol(argv[1], &end, 10);
  return argv[1] == 0;
}
