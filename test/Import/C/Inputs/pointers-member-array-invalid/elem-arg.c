// Passing a slot as a pointer argument.
struct H { int *m[4]; };
struct H g;
int use(const int *p) { return *p; }
int main(void) { return use(g.m[0]); }
