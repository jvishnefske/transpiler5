// Incrementing a slot in place.
struct H { int *m[4]; };
struct H g;
int main(void) { g.m[0]++; return 0; }
