#include <string.h>
typedef unsigned char uint8_t;
int g(const uint8_t *p, unsigned int n) {
  uint8_t buf[4];
  if (p != 0) {
    memcpy(buf, p, 4);
  }
  if (p == 0)
    return (int)n;
  return (int)*(p + 1) + (int)n;
}
int main(void) {
  uint8_t a[8] = {0};
  uint8_t b[8] = {0};
  return g(a, 1u) + g(b, 2u) + g(0, 3u);
}
