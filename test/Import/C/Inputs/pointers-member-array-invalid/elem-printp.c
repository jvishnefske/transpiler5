// Printing a slot with %p.
int printf(const char *, ...);
struct H { void *m[4]; };
struct H g;
int main(void) { printf("%p\n", g.m[0]); return 0; }
