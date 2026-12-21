#include <stdio.h>
#include <stdlib.h>
int main(int argc, char **argv) {
  char *end;
  return (int)strtol(argv[1] + 1, &end, 10);
}
