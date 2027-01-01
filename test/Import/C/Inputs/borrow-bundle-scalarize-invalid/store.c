#include <stddef.h>
#include <stdint.h>
typedef struct { uint8_t *buf; size_t *n; } bundle;
static void use(bundle *p, uint8_t *q) { p->buf = q; *p->n += 1; }
int main(void) {
  bundle b; uint8_t d[4]; uint8_t e[4]; size_t k = 0;
  b.buf = d; b.n = &k;
  use(&b, e);
  return (int)k;
}
