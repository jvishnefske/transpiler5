typedef unsigned char u8;
static int f(const u8 *a, const u8 *b) { return a[0] + b[0]; }
int run_same(const u8 *p) { return f(p, p); }
int run_cursor(const u8 *p) { return f(p, p + 4); }
int run_runtime(const u8 *p, int i, int j) { return f(p + i, p + j); }
