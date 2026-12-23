#include <stddef.h>
#include <stdint.h>
typedef struct { uint8_t pad[4]; size_t *n; } bundle;
static void use(bundle *p) { *p->n += p->pad[0]; }
int main(void) {
  bundle b; size_t k = 0;
  b.pad[0] = 3; b.n = &k;
  use(&b);
  return (int)k;
}
