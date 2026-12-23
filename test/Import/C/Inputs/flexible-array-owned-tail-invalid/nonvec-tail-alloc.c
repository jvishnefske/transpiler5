// FR-95 frontier: an element with no Vec mapping (long double) keeps the
// record outside the admission — its allocation gets the FAM rejection.
#include <stdlib.h>
typedef struct {
  unsigned short size;
  long double t[];
} nv;

int use_nv(unsigned long n) {
  nv *p = malloc(n * sizeof(long double) + sizeof(nv));
  if (p == NULL) return 1;
  p->t[0] = 4;
  free(p);
  return 0;
}
