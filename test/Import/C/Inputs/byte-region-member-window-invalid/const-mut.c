typedef unsigned char u8;
struct B { u8 a[8]; u8 b[8]; };
static void bump(u8 *p) { p[0] = 1; }
void f(const struct B *c) {
  bump((void *)c->a);
}
