#include <string.h>
typedef unsigned char uint8_t;
int h(const uint8_t *p, unsigned int n) {
  uint8_t buf[4];
  if (p != 0) {
    memcpy(buf, p, 4);
    p = buf;
    n = n + p[0];
  }
  return (int)n;
}
int main(void) {
  uint8_t a[8];
  uint8_t b[8];
  return h(a, 1u) + h(b, 2u) + h(0, 3u);
}
