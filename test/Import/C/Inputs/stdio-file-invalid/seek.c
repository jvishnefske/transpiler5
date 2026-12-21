#include <stdio.h>
int main(void) {
  FILE *f = fopen("t13_seek.txt", "r");
  fseek(f, 0, 0);
  fclose(f);
  return 0;
}
