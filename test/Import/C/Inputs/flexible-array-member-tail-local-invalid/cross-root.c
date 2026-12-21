// Rebinding across two member-read roots: the historical join rejection.
#include <stdint.h>
struct hs_index { uint16_t size; int16_t index[]; };
struct enc { uint16_t n; struct hs_index *si1; struct hs_index *si2; uint8_t buffer[]; };
void f(struct enc *hse) {
  struct hs_index *a = hse->si1;
  struct hs_index *b = hse->si2;
  int16_t *index = a->index;
  index[0] = 1;
  index = b->index;
  index[0] = 2;
}
