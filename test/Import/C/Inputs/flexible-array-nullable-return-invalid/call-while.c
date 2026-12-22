// The retry loop rebinds the local each iteration; the Option temp would be
// moved more than once, so the shape is not claimed.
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
  unsigned total = 0;
  while ((b = bag_alloc(n)) != NULL) {
    total += b->n;
    free(b);
    n--;
  }
  return total;
}
