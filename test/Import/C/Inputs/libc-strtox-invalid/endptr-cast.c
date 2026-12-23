// The float form takes the same refusal, and a CAST is not a null pointer
// constant however pointer-shaped it looks.
#include <stdio.h>
#include <stdlib.h>
int main(void) {
  char buf[8] = "42x";
  double d = strtod(buf, (char **)buf);
  printf("%f\n", d);
  return 0;
}
