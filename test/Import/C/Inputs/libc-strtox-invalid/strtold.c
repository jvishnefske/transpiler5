#include <stdio.h>
#include <stdlib.h>
int main(void) {
  char buf[8] = "42";
  long double g = strtold(buf, NULL);
  printf("%Lf\n", g);
  return 0;
}
