#include <stdio.h>

void printLine(const char *line) {
  if (line != NULL) {
    printf("%s\n", line);
  }
}

void bad(void) {
  const char *data = "";
  printLine(data);
}

int main(int argc, char **argv) {
  if (argc >= 1) {
    bad();
  }
  return 0;
}
