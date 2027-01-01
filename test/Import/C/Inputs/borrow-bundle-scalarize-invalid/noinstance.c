#include <stddef.h>
#include <stdint.h>
typedef struct { uint8_t *buf; size_t *n; } bundle;
static void build(uint8_t *out, size_t *n) {
  bundle oi;
  oi.buf = out;
  oi.n = n;
  (void)oi;
}
int main(void) {
  uint8_t d[4]; size_t k = 0;
  build(d, &k);
  return (int)k;
}
