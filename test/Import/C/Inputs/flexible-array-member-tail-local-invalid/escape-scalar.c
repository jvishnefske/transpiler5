// COMPOSE pin: an undefined scalar-ref callee receives a fresh borrow of
// the PROJECTED element at the local's current cursor — the owned-root
// FR-94 escape behavior, one projection deeper.
#include <stdint.h>
struct hs_index { uint16_t size; int16_t index[]; };
struct enc { uint16_t n; struct hs_index *search_index; uint8_t buffer[]; };
void take(int16_t *p);
void f(struct enc *hse) {
  struct hs_index *hsi = hse->search_index;
  int16_t *const index = hsi->index;
  take(index);
}
