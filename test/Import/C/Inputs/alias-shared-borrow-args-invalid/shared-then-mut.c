typedef unsigned char u8;
static void f(const u8 *in, u8 *out) { out[0] = in[1]; }
void run(u8 *p) { f(p, p + 8); }
