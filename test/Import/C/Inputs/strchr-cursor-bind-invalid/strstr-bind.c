#include <string.h>
int main(void) {
  char a[8] = "ab";
  char *p = strstr(a, "b");
  return p == 0;
}
