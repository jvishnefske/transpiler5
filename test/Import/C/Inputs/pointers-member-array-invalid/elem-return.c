// Returning a slot value.
struct H { int *m[4]; };
struct H g;
int *f(void) { return g.m[0]; }
