// FR-96 admits a DIRECT malloc into an Option member and nothing else; a
// nullable allocator CALL stored there keeps the member's own rejection.
#include <stdlib.h>
struct hs_index { unsigned short size; short index[]; };
typedef struct { unsigned short n; struct hs_index *si; unsigned char buf[]; } enc;
static struct hs_index *idx_alloc(unsigned short n) {
  if (n == 0) return NULL;
  struct hs_index *x = malloc(sizeof(struct hs_index) + n * sizeof(short));
  if (x == NULL) return NULL;
  x->size = n;
  return x;
}
enc *enc_alloc(unsigned short n) {
  enc *e = malloc(sizeof(enc) + n);
  if (e == NULL) return NULL;
  e->n = n;
  e->si = idx_alloc(n);
  return e;
}
