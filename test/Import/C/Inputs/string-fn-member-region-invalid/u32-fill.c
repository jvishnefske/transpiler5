#include <string.h>
struct K { unsigned int words[8]; };
struct C { struct K key; unsigned int n; };
void f(struct C *c, int b) {
  memset(c->key.words, b, 8);
}
int main(void) {
  struct C c;
  f(&c, 3);
  return (int)(c.key.words[0] & 1u);
}
