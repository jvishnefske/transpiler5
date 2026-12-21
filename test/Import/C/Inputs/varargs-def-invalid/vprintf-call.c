#include <stdio.h>
int main(void) {
  __builtin_va_list ap;
  vprintf("%d\n", ap);
  return 0;
}
