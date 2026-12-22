// The member-read root reassigned before the binding: planFamLift's
// mutatesVar gate never records it, so the tail decay keeps the historical
// non-address rejection at the binding.
#include <stdint.h>
struct hs_index { uint16_t size; int16_t index[]; };
struct enc { uint16_t n; struct hs_index *si1; struct hs_index *si2; uint8_t buffer[]; };
void f(struct enc *hse) {
  struct hs_index *hsi = hse->si1;
  uint16_t first = hsi->size;
  hsi = hse->si2;
  int16_t *const index = hsi->index;
  index[0] = (int16_t)first;
}
