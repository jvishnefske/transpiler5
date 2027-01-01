#include <stddef.h>
#include <stdint.h>
typedef struct { uint8_t *buf; size_t *n; } bundle;
static void take(bundle v, bundle *p) { *p->n += v.buf[0]; }
int main(void) {
  bundle b; uint8_t d[4]; size_t k = 0;
  d[0] = 1; b.buf = d; b.n = &k;
  take(b, &b);
  return (int)k;
}
