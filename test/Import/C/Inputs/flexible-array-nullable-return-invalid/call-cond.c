// A conditional expression is not a recognized allocation initializer.
#include <stdlib.h>
typedef struct { unsigned short n; unsigned char buf[]; } bag;
static bag *bag_alloc(unsigned short n) {
  if (n == 0) return NULL;
  bag *b = malloc(sizeof(bag) + n);
  if (b == NULL) return NULL;
  b->n = n;
  return b;
}
unsigned use(int c, unsigned short n) {
  bag *b = c ? bag_alloc(n) : bag_alloc(n + 1);
  unsigned result = b->n;
  free(b);
  return result;
}
