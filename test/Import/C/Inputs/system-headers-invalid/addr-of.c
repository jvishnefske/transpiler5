#include <stdlib.h>
int main(void) {
  int (*fp)(int) = abs;
  return fp(-3);
}
