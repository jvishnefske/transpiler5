#include <stdio.h>
int main(void) {
  FILE *f = fopen("t13_rewind.txt", "r");
  rewind(f);
  fclose(f);
  return 0;
}
