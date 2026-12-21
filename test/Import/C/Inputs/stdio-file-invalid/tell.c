#include <stdio.h>
int main(void) {
  FILE *f = fopen("t13_tell.txt", "r");
  ftell(f);
  fclose(f);
  return 0;
}
