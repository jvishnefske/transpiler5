#include <stddef.h>
#include <stdint.h>
typedef struct { void *raw; size_t *n; } bundle;
static void use(bundle *p) { *p->n += (p->raw != 0); }
int main(void) {
  bundle b; uint8_t d[4]; size_t k = 0;
  b.raw = d; b.n = &k;
  use(&b);
  return (int)k;
}
