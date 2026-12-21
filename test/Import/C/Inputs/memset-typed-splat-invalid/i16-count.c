#include <string.h>
#include <stdint.h>
int16_t f(int n) {
  int16_t a[8];
  memset(a, 0xFF, (unsigned long)n * 2u);
  return a[0];
}
int main(void) { return (int)(f(8) & 1); }
