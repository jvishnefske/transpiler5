#include <stddef.h>
#include <stdint.h>
struct inner { int v; };
typedef struct { struct inner *ip; size_t *n; } bundle;
static void use(bundle *p) { *p->n += (size_t)p->ip->v; }
int main(void) {
  bundle b; struct inner s; size_t k = 0;
  s.v = 2; b.ip = &s; b.n = &k;
  use(&b);
  return (int)k;
}
