// Returning the member-read local: member-read locals are never
// famAllocLocals, so the owned-return arm cannot claim the function and the
// returned-pointer rejection stays (measured, full wording).
struct hs_index { unsigned short size; short index[]; };
struct enc { unsigned short n; struct hs_index *search_index; unsigned char buffer[]; };

struct hs_index *peek(struct enc *e) {
  struct hs_index *hsi = e->search_index;
  return hsi;
}
