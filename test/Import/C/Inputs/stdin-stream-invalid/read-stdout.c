#include <stdio.h>
int main(void) {
  char b[8];
  fread(b, 1, 8, stdout);
  return b[0];
}
