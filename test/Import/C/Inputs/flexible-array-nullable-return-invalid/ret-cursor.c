// A cursor into the callee's own owned record would dangle once the record
// drops at the end of the callee; the Option lift changes nothing here.
#include <stdlib.h>
typedef struct { unsigned short n; unsigned char buf[]; } bag;
static bag *bag_alloc(unsigned short n) {
  if (n == 0) return NULL;
  bag *b = malloc(sizeof(bag) + n);
  if (b == NULL) return NULL;
  b->n = n;
  return b;
}
unsigned char *first(unsigned short n) {
  bag *b = bag_alloc(n);
  if (b == NULL) return NULL;
  return b->buf;
}
