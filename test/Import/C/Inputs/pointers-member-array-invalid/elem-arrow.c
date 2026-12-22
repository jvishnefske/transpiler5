// The same through a struct-POINTER instance path, which the per-instance
// model cannot key at all.
struct H { int *m[4]; };
int f(const struct H *h) { return *h->m[0]; }
