#include <stddef.h>
#include <stdint.h>
typedef struct node { struct node *next; uint8_t *buf; size_t *n; } node;
static void use(node *p) { *p->n += 1; }
int main(void) {
  node b; uint8_t d[4]; size_t k = 0;
  b.next = 0; b.buf = d; b.n = &k;
  use(&b);
  return (int)k;
}
