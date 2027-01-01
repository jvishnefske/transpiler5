#include <string.h>
typedef unsigned char uint8_t;
void mix(uint8_t *d, const char *s, unsigned n) {
  memcpy(d, s, n);
}
int main(void) {
  uint8_t b[4];
  uint8_t c[4];
  mix(b, "ab", 2u);
  mix(c, "cd", 2u);
  return 0;
}
