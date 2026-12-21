// The result used directly as a call argument is never bound to an owned
// local, so nothing claims it.
#include <stdlib.h>
typedef struct { unsigned short n; unsigned char buf[]; } bag;
bag *bag_lookup(unsigned short n);
bag *bag_alloc(unsigned short n) {
  if (n == 0) return NULL;
  bag *b = malloc(sizeof(bag) + n);
  if (b == NULL) return NULL;
  b->n = n;
  return b;
}
static unsigned take(const bag *b) { return b->n; }
unsigned use(unsigned short n) { return take(bag_lookup(n)); }
