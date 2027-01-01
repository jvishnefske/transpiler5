// Copying a slot out into a pointer local.
struct H { int *m[4]; };
struct H g;
int main(void) { const int *p = g.m[1]; return *p; }
