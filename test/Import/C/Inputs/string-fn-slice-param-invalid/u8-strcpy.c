#include <string.h>
typedef unsigned char uint8_t;
void put(uint8_t *d) {
  strcpy(d, "x");
}
int main(void) {
  uint8_t b[4];
  uint8_t c[4];
  put(b);
  put(c);
  return 0;
}
