// Every return site is NULL: there is no owned return at all, so the
// function is not an allocator and its result is not a record.
#include <stdlib.h>
typedef struct { unsigned short n; unsigned char buf[]; } bag;
static bag *never(unsigned short n) { (void)n; return NULL; }
unsigned use(unsigned short n) {
  const bag *b = never(n);
  return b ? b->n : 0;
}
