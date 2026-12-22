// A global cannot hold the owned record (globals have no owner model here).
#include <stdlib.h>
typedef struct { unsigned short n; unsigned char buf[]; } bag;
static bag *bag_alloc(unsigned short n) {
  if (n == 0) return NULL;
  bag *b = malloc(sizeof(bag) + n);
  if (b == NULL) return NULL;
  b->n = n;
  return b;
}
static bag *g;
unsigned use(unsigned short n) {
  g = bag_alloc(n);
  return g->n;
}
