typedef unsigned char u8;
static int f(u8 *a, const u8 *b) { a[0] = 1; return a[0] + b[0]; }
int run(u8 *p) { return f(p, p + 1); }
