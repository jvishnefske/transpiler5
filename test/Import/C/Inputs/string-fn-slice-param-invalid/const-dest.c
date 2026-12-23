#include <string.h>
typedef unsigned char uint8_t;
void wipe(const uint8_t *d, unsigned n) {
  memset(d, 0, n);
}
int main(void) {
  uint8_t b[4];
  uint8_t c[4];
  wipe(b, 4u);
  wipe(c, 4u);
  return 0;
}
