// FR-95 frontier: the void-pointee WILDCARD stays u8-only — void* cursor
// arithmetic is byte-granular and would miscompile over a Vec<i16>.
typedef struct {
  unsigned short size;
  short index[];
} hs_index;

int void_view(const hs_index *h) {
  const void *w = h->index;
  return w != 0;
}
