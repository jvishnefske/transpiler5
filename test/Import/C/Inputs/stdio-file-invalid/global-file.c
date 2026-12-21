#include <stdio.h>
FILE *g_file;
int main(void) {
  g_file = fopen("t13_global.txt", "r");
  if (!g_file)
    return 1;
  fclose(g_file);
  return 0;
}
