#include <string.h>
#include <stdint.h>
struct S { int16_t a[8]; int16_t b[8]; unsigned int n; };
int f(const struct S *s) {
  return memcmp(s->a, s->b, 16);
}
int main(void) {
  struct S s;
  s.a[0] = 1;
  s.b[0] = 2;
  return f(&s) & 1;
}
