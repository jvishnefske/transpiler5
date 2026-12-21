#include <stdio.h>
#include <stdlib.h>
int main(int argc, char **argv) {
  printf("before abort %d\n", argc);
  if (argc > 0)
    abort();
  return 0;
}
