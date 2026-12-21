#include <stdio.h>
#include <stdlib.h>

/* Row 0 is the refused form; row 1 exists only so the index is a real
   choice that neither compiler can fold away. argc is 1, so row 0 wins. */
static const char subject[2][8] = {"0x1p3", "1.5"};

int main(int argc, char **argv) {
  char buf[8];
  int j;
  for (j = 0; j < 8; j++) {
    buf[j] = subject[argc - 1][j];
  }
  printf("%.6f\n", atof(buf));
  return 0;
}
