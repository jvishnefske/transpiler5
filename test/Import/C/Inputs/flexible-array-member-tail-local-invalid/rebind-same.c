// COMPOSE pin: a non-const tail local rebound mid-loop to the SAME member
// stays one region (one base) — the rebinding just resets the cursor.
#include <stdint.h>
struct hs_index { uint16_t size; int16_t index[]; };
struct enc { uint16_t n; struct hs_index *search_index; uint8_t buffer[]; };
void f(struct enc *hse) {
  struct hs_index *hsi = hse->search_index;
  int16_t *index = hsi->index;
  for (uint16_t i = 0; i < 4; i++) {
    index[i] = 1;
    if (i == 2) index = hsi->index;
  }
}
