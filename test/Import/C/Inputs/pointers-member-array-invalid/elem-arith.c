// Pointer arithmetic on a slot value.
struct H { int *m[4]; };
struct H g;
int main(void) { return *(g.m[0] + 1); }
