// FR-95 frontier: the multiply factor 3 does not fold to sizeof(short)==2,
// so the element count is not extractable — the allocation keeps the
// dedicated FAM rejection (never a silently mis-sized tail).
#include <stdlib.h>
typedef struct {
  unsigned short size;
  short index[];
} hs_index;

int use_mismatch(unsigned long n) {
  hs_index *p = malloc(n * 3 + sizeof(hs_index));
  if (p == NULL) return 1;
  p->index[0] = 4;
  free(p);
  return 0;
}
