// An assignment to a PRE-DECLARED local is not the declaration-bound shape
// the claim requires (the local's owned type is fixed at its declaration).
#include <stdlib.h>
typedef struct { unsigned short n; unsigned char buf[]; } bag;
static bag *bag_alloc(unsigned short n) {
  if (n == 0) return NULL;
  bag *b = malloc(sizeof(bag) + n);
  if (b == NULL) return NULL;
  b->n = n;
  return b;
}
unsigned use(unsigned short n) {
  bag *b;
  b = bag_alloc(n);
  unsigned result = b->n;
  free(b);
  return result;
}
