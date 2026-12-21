#include <string.h>
#include <stdint.h>
struct S { int16_t a[8]; int16_t b[8]; unsigned int n; };
void f(struct S *s) {
  memcpy(s->a, s->b, 16);
}
int main(void) {
  struct S s;
  s.b[0] = 5;
  f(&s);
  return (int)(s.a[0] & 1);
}
