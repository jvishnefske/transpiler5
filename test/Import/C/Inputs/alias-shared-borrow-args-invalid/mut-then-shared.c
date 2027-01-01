typedef unsigned char u8;
static void f(u8 *out, const u8 *in) { out[0] = in[1]; }
void run(u8 *p) { f(p + 8, p); }
