#include <stdio.h>
int main(void) {
  char b[8];
  int x = 0;
  b[0] = 0;
  sscanf(b, "%d", &x);
  return x;
}
