// The null test is not the guard adjacent to the binding: the payload was
// already unwrapped, so there is no discriminant left to read.
#include <stdlib.h>
typedef struct { unsigned short n; unsigned char buf[]; } bag;
static bag *bag_alloc(unsigned short n) {
  if (n == 0) return NULL;
  bag *b = malloc(sizeof(bag) + n);
  if (b == NULL) return NULL;
  b->n = n;
  return b;
}
unsigned late(unsigned short n) {
  bag *b = bag_alloc(n);
  unsigned v = 0;
  if (b == NULL) return 0;
  v = b->n;
  free(b);
  return v;
}
