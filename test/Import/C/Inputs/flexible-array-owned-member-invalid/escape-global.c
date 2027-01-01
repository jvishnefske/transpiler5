// The member-read local escaping to a global would outlive every projection;
// the global's region keeps the non-address rejection (measured).
struct hs_index { unsigned short size; short index[]; };
struct enc { unsigned short n; struct hs_index *search_index; unsigned char buffer[]; };

struct hs_index *g;

void peek(struct enc *e) {
  struct hs_index *hsi = e->search_index;
  g = hsi;
}
