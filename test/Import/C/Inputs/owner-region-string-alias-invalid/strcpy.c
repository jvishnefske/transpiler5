#include <string.h>

static void scpy(char *dst, const char *src) { strcpy(dst, src); }

int main(void) {
  char a[16];
  memset(a, 0, 16);
  a[0] = 'a';
  a[1] = 0;
  scpy(&a[8], &a[0]);
  return a[8];
}
