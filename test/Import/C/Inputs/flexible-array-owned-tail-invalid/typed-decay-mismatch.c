// FR-95 frontier: a decay of the ADMITTED typed tail to a pointer of a
// DIFFERENT element type cannot ride the cursor — even a SAME-SIZE
// mismatch (unsigned short over an i16 Vec, which a byte-granular check
// would miss) rejects: the region walk never binds the mismatched decay,
// so the assignment keeps the non-address wording (measured).
typedef struct {
  unsigned short size;
  short index[];
} hs_index;

unsigned short bad_view(const hs_index *h) {
  const unsigned short *w = h->index;
  return w[0];
}
