// An admitted record behind a GLOBAL pointer has no recognized allocation
// (nothing owns the tail): the shape stays located — the pointer global
// itself has no target object, so the `g->tail[0]` access never resolves.
typedef struct {
  unsigned short n;
  unsigned char tail[];
} rec;

rec *g;

unsigned char peek(void) {
  return g->tail[0];
}
