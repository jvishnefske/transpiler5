#include <string.h>
struct T { char name[8]; unsigned int n; };
void f(struct T *t) {
  strcpy(t->name, "hi");
}
int main(void) {
  struct T t;
  f(&t);
  return (int)t.name[0] & 1;
}
