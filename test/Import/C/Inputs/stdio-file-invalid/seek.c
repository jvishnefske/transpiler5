#include <stdio.h>
int main(void) {
  FILE *f = fopen("t13_seek.txt", "r");
  if (!f)
    return 1;
  fseek(f, 0, 0);
  fclose(f);
  return 0;
}
