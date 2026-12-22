#include <stdio.h>
int main(void) {
  FILE *f = fopen("t13_append.txt", "a");
  if (!f)
    return 1;
  fclose(f);
  return 0;
}
