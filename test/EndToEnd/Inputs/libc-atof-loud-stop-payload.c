#include <stdio.h>
#include <stdlib.h>

static const char subject[2][8] = {"nan(1)", "1.5"};

int main(int argc, char **argv) {
  char buf[8];
  int j;
  for (j = 0; j < 8; j++) {
    buf[j] = subject[argc - 1][j];
  }
  printf("%.6f\n", atof(buf));
  return 0;
}
