typedef unsigned char u8;
struct B { u8 a[8]; u8 b[8]; };
static void two(u8 *x, u8 *y) {
  x[0] = 1;
  y[0] = 2;
}
int main(void) {
  struct B s;
  two(s.a, s.b);
  return 0;
}
