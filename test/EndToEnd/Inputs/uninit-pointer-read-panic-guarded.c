#include <stdio.h>

void printLine(const char *line) {
  if (line != NULL) {
    printf("%s\n", line);
  }
}

int main(int argc, char **argv) {
  char *data;
  int i;
  printf("start %d\n", argc);
  for (i = 0; i < argc + 1; i++) {
    if (argc >= 2) {
      printLine(data);
    } else {
      printf("defined %d\n", i);
    }
  }
  printf("end %d\n", argc);
  return 0;
}
