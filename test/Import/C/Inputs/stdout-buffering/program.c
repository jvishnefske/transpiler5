#include <stdio.h>
#include <stdlib.h>
int main(int argc, char **argv) {
  printf("v=%d", argc);
  printf("\n");
  if (argc > 1)
    exit(2);
  return 0;
}
