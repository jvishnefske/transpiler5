// `&e->search_index` escapes the static model: the pointer-to-pointer local
// keeps its historical rejection wording (measured).
#include <stdlib.h>
struct hs_index { unsigned short size; short index[]; };
struct enc { unsigned short n; struct hs_index *search_index; unsigned char buffer[]; };

void grab(struct enc *e) {
  struct hs_index **p = &e->search_index;
  *p = NULL;
}
