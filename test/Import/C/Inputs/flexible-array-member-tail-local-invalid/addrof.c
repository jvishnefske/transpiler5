// COMPOSE pin: the second-order pointer decomposes; the write through it
// lands on the fresh projected element place (the fr98-f2b owned-root
// precedent).
#include <stdint.h>
struct hs_index { uint16_t size; int16_t index[]; };
struct enc { uint16_t n; struct hs_index *search_index; uint8_t buffer[]; };
void f(struct enc *hse) {
  struct hs_index *hsi = hse->search_index;
  int16_t *index = hsi->index;
  int16_t **pp = &index;
  **pp = 3;
}
