#include <string.h>
#include <stdint.h>
struct S { int16_t last[8]; unsigned int n; };
void f(struct S *s, int c) {
  memset(s->last, c, sizeof(s->last));
}
int main(void) {
  struct S s;
  f(&s, 3);
  return (int)(s.last[0] & 1);
}
