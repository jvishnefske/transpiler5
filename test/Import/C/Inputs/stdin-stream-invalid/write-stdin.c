#include <stdio.h>
int main(void) {
  char b[8];
  b[0] = 'x';
  fwrite(b, 1, 1, stdin);
  return 0;
}
