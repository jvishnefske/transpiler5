#include <string.h>
typedef unsigned char u8;
struct H { u8 head[4]; u8 tail[]; };
void f(struct H *h, unsigned n) {
  memset(h->tail, 0, n);
}
