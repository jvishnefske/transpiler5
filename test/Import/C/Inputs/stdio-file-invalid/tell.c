#include <stdio.h>
int main(void) {
  FILE *f = fopen("t13_tell.txt", "r");
  if (!f)
    return 1;
  ftell(f);
  fclose(f);
  return 0;
}
