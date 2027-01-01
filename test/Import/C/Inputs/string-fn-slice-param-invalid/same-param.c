#include <string.h>
typedef unsigned char uint8_t;
void shift(uint8_t *p, unsigned n) {
  memcpy(p, p + 1, n);
}
int main(void) {
  uint8_t b[4];
  uint8_t c[4];
  shift(b, 2u);
  shift(c, 2u);
  return 0;
}
