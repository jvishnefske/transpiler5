#include <string.h>
typedef unsigned char uint8_t;
void w(uint8_t *p, unsigned int n) {
  uint8_t src[4] = {1, 2, 3, 4};
  if (p != 0) {
    memcpy(p, src, 4);
  }
  (void)n;
}
int main(void) {
  uint8_t a[8];
  uint8_t b[8];
  w(a, 1u);
  w(b, 2u);
  w(0, 3u);
  return 0;
}
