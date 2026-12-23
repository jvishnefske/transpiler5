// FR-95 frontier: FR-94's plain-add byte form over a TYPED tail — no
// multiply, so the byte count cannot be divided at compile time. The u8
// arm keeps its byte-count path; the typed arm rejects the allocation.
#include <stdlib.h>
typedef struct {
  unsigned short size;
  short index[];
} hs_index;

int use_add(unsigned long n) {
  hs_index *p = malloc(sizeof(hs_index) + n);
  if (p == NULL) return 1;
  p->index[0] = 4;
  free(p);
  return 0;
}
