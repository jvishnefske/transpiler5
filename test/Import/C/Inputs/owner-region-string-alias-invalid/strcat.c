#include <string.h>

static void scat(char *dst, const char *src) { strcat(dst, src); }

int main(void) {
  char a[16];
  memset(a, 0, 16);
  a[0] = 'a';
  a[1] = 0;
  a[8] = 'x';
  a[9] = 0;
  scat(&a[8], &a[0]);
  return a[8];
}
