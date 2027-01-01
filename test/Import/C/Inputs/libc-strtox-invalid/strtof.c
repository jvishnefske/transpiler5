#include <stdio.h>
#include <stdlib.h>
int main(void) {
  char buf[8] = "42";
  float f = strtof(buf, NULL);
  printf("%f\n", f);
  return 0;
}
