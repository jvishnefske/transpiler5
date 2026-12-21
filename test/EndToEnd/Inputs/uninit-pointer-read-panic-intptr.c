#include <stdio.h>

void printIntPtrLine(const int *intNumber) {
  printf("%d\n", *intNumber);
}

void bad(void) {
  const int *data;
  printIntPtrLine(data);
}

void good(int seed) {
  int data;
  data = 4 + seed;
  const int *data_addr;
  data_addr = &data;
  printIntPtrLine(data_addr);
}

int main(int argc, char **argv) {
  if (argc >= 2) {
    bad();
  } else {
    good(argc);
  }
  printf("done %d\n", argc);
  return 0;
}
