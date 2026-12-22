// Reached through a function pointer the callee is unknown at the call site,
// so no owned-return classification applies.
#include <stdlib.h>
typedef struct { unsigned short n; unsigned char buf[]; } bag;
static bag *bag_alloc(unsigned short n) {
  if (n == 0) return NULL;
  bag *b = malloc(sizeof(bag) + n);
  if (b == NULL) return NULL;
  b->n = n;
  return b;
}
typedef bag *(*mk)(unsigned short);
unsigned use(unsigned short n) {
  mk f = bag_alloc;
  bag *b = f(n);
  unsigned result = b->n;
  free(b);
  return result;
}
