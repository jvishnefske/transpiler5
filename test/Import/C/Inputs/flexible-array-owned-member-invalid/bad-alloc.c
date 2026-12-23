// An alloc form the planner cannot size (no sizeof(struct hs_index) addend)
// poisons the field: the write keeps the member-wall wording and note.
#include <stdlib.h>
struct hs_index { unsigned short size; short index[]; };
struct enc { unsigned short n; struct hs_index *search_index; unsigned char buffer[]; };

void bad_alloc(struct enc *e, unsigned long n) {
  e->search_index = malloc(n);
}
