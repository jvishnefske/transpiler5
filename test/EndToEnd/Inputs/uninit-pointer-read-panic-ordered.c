#include <stdio.h>

void printLine(const char *line) {
  if (line != NULL) {
    printf("%s\n", line);
  }
}

void bad(int seed) {
  const char *data = "";
  printf("before %d\n", seed);
  printLine(data);
  printf("after %d\n", seed);
}

int main(int argc, char **argv) {
  if (argc >= 1) {
    bad(argc);
  }
  return 0;
}
