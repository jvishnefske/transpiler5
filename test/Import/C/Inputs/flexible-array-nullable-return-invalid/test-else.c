// A guard with an `else` would use the payload in the else arm, where the
// deferred unwrap has not run.
#include <stdlib.h>
typedef struct { unsigned short n; unsigned char buf[]; } bag;
static bag *bag_alloc(unsigned short n) {
  if (n == 0) return NULL;
  bag *b = malloc(sizeof(bag) + n);
  if (b == NULL) return NULL;
  b->n = n;
  return b;
}
unsigned with_else(unsigned short n) {
  bag *b = bag_alloc(n);
  if (b == NULL) {
    return 0;
  } else {
    unsigned v = b->n;
    free(b);
    return v;
  }
}
