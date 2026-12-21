#include <stdio.h>
int main(void) {
  int x = 0;
  FILE *f = fopen("fr183_fscanf.txt", "r");
  fscanf(f, "%d", &x);
  fclose(f);
  return x;
}
