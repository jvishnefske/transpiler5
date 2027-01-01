#include <string.h>
typedef unsigned char uint8_t;
int len_of(const uint8_t *s) {
  return (int)strlen(s);
}
int main(void) {
  uint8_t b[4];
  uint8_t c[4];
  b[0] = 0;
  c[0] = 0;
  return len_of(b) + len_of(c);
}
