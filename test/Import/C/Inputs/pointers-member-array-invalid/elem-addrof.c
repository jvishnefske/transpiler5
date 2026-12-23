// Taking the address OF a slot hands out a pointer to the inert i64.
struct H { int *m[4]; };
struct H g;
int main(void) { int **q = &g.m[0]; return **q; }
