#include <stdio.h>
int main(void) {
  return fputs("x", stdout) < 0;
}
