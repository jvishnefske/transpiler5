// The FR-94 whole-record rejection covers the member-holding container: a
// fields-only C copy could duplicate the owned payload, so the site rejects.
struct hs_index { unsigned short size; short index[]; };
struct enc { unsigned short n; struct hs_index *search_index; unsigned char buffer[]; };

void clone_enc(struct enc *a, const struct enc *b) {
  *a = *b;
}
