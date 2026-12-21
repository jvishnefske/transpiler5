#include <string.h>
#include <stdint.h>
int16_t f(void) {
  int16_t a[8];
  memset(a + 1, 0xFF, 14);
  return a[1];
}
int main(void) { return (int)(f() & 1); }
