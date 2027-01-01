// The guard BODY names the bound local: reading the payload the guard just
// proved absent has no representation, so the shape is not a claimed guard.
#include <stdlib.h>
typedef struct { unsigned short n; unsigned char buf[]; } bag;
static bag *bag_alloc(unsigned short n) {
  if (n == 0) return NULL;
  bag *b = malloc(sizeof(bag) + n);
  if (b == NULL) return NULL;
  b->n = n;
  return b;
}
unsigned guard_uses(unsigned short n) {
  bag *b = bag_alloc(n);
  if (b == NULL) {
    free(b);
    return 0;
  }
  unsigned v = b->n;
  free(b);
  return v;
}
