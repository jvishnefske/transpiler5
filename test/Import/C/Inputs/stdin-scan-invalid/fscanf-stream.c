#include <stdio.h>
int main(void) {
  int x = 0;
  FILE *f = fopen("fr183_fscanf.txt", "r");
  if (!f)
    return 1;
  fscanf(f, "%d", &x);
  fclose(f);
  return x;
}
