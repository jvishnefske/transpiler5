#include <stddef.h>
#include <stdint.h>
typedef struct { uint8_t *buf; size_t *n; } bundle;
static void use(bundle *p, bundle *q) { p = q; *p->n += 1; }
int main(void) {
  bundle b;
  bundle c;
  uint8_t d[4];
  size_t k = 0;
  b.buf = d; b.n = &k; c.buf = d; c.n = &k;
  use(&b, &c);
  return (int)k;
}
