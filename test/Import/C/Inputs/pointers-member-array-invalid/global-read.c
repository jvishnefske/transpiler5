// THE LOAD-BEARING ARM. This global imports (pointers-member-array.c pins
// the folded `[0, 0]` image for exactly this initializer); reading an
// element of it back must reject, because the fold discarded `&a`.
struct H { int *m[2]; int n; };
int a = 1;
int b = 2;
struct H g = { { &a, &b }, 7 };
int main(void) { return *g.m[0]; }
