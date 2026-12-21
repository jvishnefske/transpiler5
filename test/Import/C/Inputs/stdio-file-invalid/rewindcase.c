#include <stdio.h>
int main(void) {
  FILE *f = fopen("t13_rewind.txt", "r");
  if (!f)
    return 1;
  rewind(f);
  fclose(f);
  return 0;
}
