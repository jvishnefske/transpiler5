#include <string.h>
struct K { unsigned int words[8]; };
struct C { struct K key; unsigned int n; };
void f(struct C *c) {
  memset(c->key.words, 0x00, 6);
}
int main(void) {
  struct C c;
  f(&c);
  return (int)(c.key.words[0] & 1u);
}
