// The re-binding form is not the declaration-bound owned-tail shape; the
// FAM-record allocation gets its dedicated rejection (never the historical
// over-counted array-of-records backing).
#include <stdlib.h>
typedef struct {
  unsigned short n;
  unsigned char tail[];
} rec;

int rebind(unsigned k) {
  rec *d;
  d = malloc(sizeof(rec) + k);
  d->n = 1;
  free(d);
  return 0;
}
