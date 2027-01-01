#include <string.h>

static void sncpy(char *dst, const char *src, int n) {
  strncpy(dst, src, (size_t)n);
}

int main(void) {
  char a[16];
  memset(a, 0, 16);
  a[0] = 'a';
  a[1] = 0;
  sncpy(&a[8], &a[0], 4);
  return a[8];
}
