// FR-95 frontier: a byte-view CAST of the typed tail (the FR-83 byte-view
// precedent is NOT extended — the corpus has zero such sites); the cast
// value never becomes an address.
typedef struct {
  unsigned short size;
  short index[];
} hs_index;

unsigned char byte_view(hs_index *h) {
  const unsigned char *b = (unsigned char *)h->index;
  return b[1];
}
