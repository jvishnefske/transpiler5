// A parameter that is WRITTEN through and then freed is not the free-only
// wrapper shape (an owned-by-value copy would take the write where C
// mutates the caller's object): the free keeps the historical unrooted
// wording. (Member READS before the free ARE the wrapper shape —
// heatshrink_decoder_free computes its byte size from the fields.)
#include <stdlib.h>
typedef struct {
  unsigned short n;
  unsigned char tail[];
} rec;

void free_after_write(rec *d) {
  d->n = 0;
  free(d);
}
