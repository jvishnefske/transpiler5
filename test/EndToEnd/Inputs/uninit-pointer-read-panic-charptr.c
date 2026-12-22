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

void good(void) {
  const char *data;
  data = "string";
  printLine(data);
}

int main(int argc, char **argv) {
  if (argc >= 2) {
    bad();
  } else {
    good();
  }
  printf("done %d\n", argc);
  return 0;
}
