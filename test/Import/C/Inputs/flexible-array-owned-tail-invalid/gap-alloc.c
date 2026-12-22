// A constructible padding-gap layout: offsetof(tail)==5 < sizeof==6, so C
// may index tail[0] inside the record's own padding. The admission requires
// the gap-free layout; the allocation gets the dedicated FAM rejection.
#include <stdlib.h>
typedef struct {
  unsigned char a;
  unsigned short b;
  unsigned char c;
  unsigned char tail[];
} gap;

int use_gap(unsigned n) {
  gap *g = malloc(sizeof(gap) + n);
  g->a = 1;
  free(g);
  return 0;
}
