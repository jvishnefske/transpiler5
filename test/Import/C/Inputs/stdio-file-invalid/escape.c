#include <stdio.h>
static int read_first(FILE *g) { return fgetc(g); }
int main(void) {
  FILE *f = fopen("t13_escape.txt", "r");
  if (!f)
    return 1;
  int c = read_first(f);
  fclose(f);
  return c;
}
