// FR-95 frontier: the gap gate is element-independent — offsetof(t)==6 <
// sizeof==8 lets C index the tail inside the record's padding, so a typed
// gap layout keeps the alloc rejection like the u8 one.
#include <stdlib.h>
typedef struct {
  int a;
  char b;
  short t[];
} gap16;

int use_gap16(unsigned long n) {
  gap16 *p = malloc(n * sizeof(short) + sizeof(gap16));
  if (p == NULL) return 1;
  p->t[0] = 4;
  free(p);
  return 0;
}
