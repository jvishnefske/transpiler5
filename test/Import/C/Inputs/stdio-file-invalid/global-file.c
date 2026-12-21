#include <stdio.h>
FILE *g_file;
int main(void) {
  g_file = fopen("t13_global.txt", "r");
  fclose(g_file);
  return 0;
}
