// The `!= NULL` polarity puts the payload use in the THEN arm, which the
// deferred unwrap does not dominate.
#include <stdlib.h>
typedef struct { unsigned short n; unsigned char buf[]; } bag;
static bag *bag_alloc(unsigned short n) {
  if (n == 0) return NULL;
  bag *b = malloc(sizeof(bag) + n);
  if (b == NULL) return NULL;
  b->n = n;
  return b;
}
unsigned positive(unsigned short n) {
  bag *b = bag_alloc(n);
  if (b != NULL) {
    unsigned v = b->n;
    free(b);
    return v;
  }
  return 0;
}
