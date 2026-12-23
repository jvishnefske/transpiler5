// A null test would read `0` and answer FALSE for a slot the source set
// to a real address — the exact silent-miscompile this file guards.
struct H { int *m[4]; };
struct H g;
int main(void) { return g.m[0] != 0; }
