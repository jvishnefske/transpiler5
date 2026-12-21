#include <string.h>
#include <stdint.h>
int16_t f(int c) {
  int16_t a[8];
  memset(a, c, sizeof(a));
  return a[0];
}
int main(void) { return (int)(f(3) & 1); }
