#include <string.h>

static void cpy(char *dst, const char *src, int n) {
  memcpy(dst, src, (size_t)n);
}

int main(void) {
  char a[64];
  memset(a, 0, 64);
  cpy(&a[4], &a[0], 4);
  return a[4];
}
