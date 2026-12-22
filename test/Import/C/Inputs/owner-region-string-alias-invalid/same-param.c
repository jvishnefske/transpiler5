#include <string.h>

static void sh(char *p, int n) { memmove(p + 2, p, (size_t)n); }

int main(void) {
  char a[8];
  memset(a, 0, 8);
  sh(a, 4);
  return a[2];
}
