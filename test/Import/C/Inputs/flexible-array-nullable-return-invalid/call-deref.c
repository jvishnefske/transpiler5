// A direct dereference of the result skips the binding entirely.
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
unsigned use(unsigned short n) { return bag_lookup(n)->n; }
