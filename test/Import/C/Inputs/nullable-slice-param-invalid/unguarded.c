#include <string.h>
typedef unsigned char uint8_t;
int f(const uint8_t *p, unsigned int n) {
  uint8_t buf[8];
  memcpy(buf, p, 8);
  if (p != 0) {
    n += 1u;
  }
  return (int)buf[0] + (int)n;
}
int main(void) {
  uint8_t a[8];
  uint8_t b[8];
  uint8_t c[8];
  return f(a, 1u) + f(b, 2u) + f(c, 3u);
}
