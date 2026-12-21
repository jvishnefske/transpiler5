#include <stdio.h>
int main(void) {
  int buf[4];
  FILE *f = fopen("t13_fread_wide.txt", "r");
  if (!f)
    return 1;
  fread(buf, 4, 4, f);
  fclose(f);
  return 0;
}
