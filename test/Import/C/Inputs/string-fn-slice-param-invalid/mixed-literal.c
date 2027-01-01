#include <string.h>
typedef unsigned char uint8_t;
int is_magic(const uint8_t *d) {
  return memcmp(d, "ab", 2) == 0;
}
int main(void) {
  uint8_t b[2];
  uint8_t c[2];
  b[0] = 'a';
  c[0] = 'b';
  return is_magic(b) + is_magic(c);
}
