#include <stdio.h>
int main(void) {
  FILE *f = fopen("t13_fprintf.txt", "w");
  if (!f)
    return 1;
  fprintf(f, "%d\n", 42);
  fclose(f);
  return 0;
}
