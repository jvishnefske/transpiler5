// A GLOBAL of an admitted record is the one type-position that can smuggle
// the non-Copy Vec tail behind a Copy derive (the staged-copy global model
// and the actor owner lift both require a Copy image), so it rejects
// located instead of dying at rustc (E0204/E0507).
typedef struct {
  unsigned short n;
  unsigned char tail[];
} rec;

rec g;

unsigned short read_global(void) {
  return g.n;
}
