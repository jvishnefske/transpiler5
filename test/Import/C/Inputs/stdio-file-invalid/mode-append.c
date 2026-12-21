#include <stdio.h>
int main(void) {
  FILE *f = fopen("t13_append.txt", "a");
  fclose(f);
  return 0;
}
