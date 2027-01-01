// Storing an address into a slot: nothing records the binding, so the
// assignment must not be dropped.
struct H { int *m[4]; };
struct H g;
int a = 1;
int main(void) { g.m[0] = &a; return 0; }
