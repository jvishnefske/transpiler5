#include <stddef.h>
#include <stdint.h>
typedef struct { uint8_t *buf; size_t *n; } bundle;
static bundle *g;
static void use(bundle *p) { *p->n += 1; }
int main(void) {
  static bundle b; static uint8_t d[4]; static size_t k = 0;
  b.buf = d; b.n = &k;
  g = &b;
  use(&b);
  return (int)k;
}
