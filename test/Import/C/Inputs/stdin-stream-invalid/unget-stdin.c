#include <stdio.h>
int main(void) {
  ungetc('a', stdin);
  return 0;
}
