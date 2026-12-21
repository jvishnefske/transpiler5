#include <string.h>
#include <stdint.h>
int16_t f(void) {
  int16_t a[8];
  int16_t b[8];
  b[0] = 5;
  memcpy(a, b, 16);
  return a[0];
}
int main(void) { return (int)(f() & 1); }
