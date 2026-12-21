// A returned PARAMETER is a borrow of the caller's object, not an owned
// value; there is no owned-return representation for it.
#include <stdlib.h>
typedef struct { unsigned short n; unsigned char buf[]; } bag;
static bag *bag_alloc(unsigned short n) {
  if (n == 0) return NULL;
  bag *b = malloc(sizeof(bag) + n);
  if (b == NULL) return NULL;
  b->n = n;
  return b;
}
bag *pick(bag *x) { return x; }
unsigned use(unsigned short n) {
  bag *b = bag_alloc(n);
  if (b == NULL) return 0;
  unsigned result = pick(b)->n;
  free(b);
  return result;
}
