#include <string.h>
#include <stdint.h>
int16_t f(void) {
  int16_t a[8];
  memset(a, 0x00, 7);
  return a[0];
}
int main(void) { return (int)(f() & 1); }
