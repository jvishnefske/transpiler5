// Walking the member pointer needs runtime cursor state (measured wording).
struct hs_index { unsigned short size; short index[]; };
struct enc { unsigned short n; struct hs_index *search_index; unsigned char buffer[]; };

void bump(struct enc *e) {
  e->search_index++;
}
