#include <string.h>
void s(const char *p, unsigned int len) {
  char buf[16] = {0};
  unsigned int n = len > 16u ? 16u : len;
  if (0 != p) {
    memcpy(buf, p, n);
  }
}
int main(void) {
  char a[4];
  char b[4];
  s(a, 4u);
  s(b, 4u);
  s(0, 0u);
  return 0;
}
