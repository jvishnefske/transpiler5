#include <stdio.h>
int main(void) {
  int buf[4];
  FILE *f = fopen("t13_fwrite_wide.txt", "w");
  if (!f)
    return 1;
  fwrite(buf, 4, 4, f);
  fclose(f);
  return 0;
}
