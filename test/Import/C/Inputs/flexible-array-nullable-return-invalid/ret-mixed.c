// Mixed owned and borrowed returns: one site yields the caller's object and
// one yields a freshly owned record. No single return type represents both.
#include <stdlib.h>
typedef struct { unsigned short n; unsigned char buf[]; } bag;
bag *lookup(unsigned short n, bag *o);
bag *mixed(unsigned short n, bag *o) {
  if (n == 0) return NULL;
  if (o) return o;
  bag *b = malloc(sizeof(bag) + n);
  if (b == NULL) return NULL;
  b->n = n;
  return b;
}
unsigned use(unsigned short n) { return lookup(n, 0)->n; }
