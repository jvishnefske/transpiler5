#include <stdio.h>
#include <stdlib.h>
#include <string.h>
int main(int argc, char **argv) {
  char *end;
  long v = strtol(argv[1], &end, 10);
  return (int)v + (int)strlen(argv[1]);
}
