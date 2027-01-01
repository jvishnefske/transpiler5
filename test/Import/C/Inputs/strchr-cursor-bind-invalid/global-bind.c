#include <string.h>
char *g;
int main(void) {
  char a[8] = "ab";
  g = strchr(a, 'a');
  return g == 0;
}
