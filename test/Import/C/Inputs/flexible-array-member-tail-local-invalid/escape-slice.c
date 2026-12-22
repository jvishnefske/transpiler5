// The callee walks its parameter, so the argument must reslice a region
// base place — the member-read root binds none (measured wording).
#include <stdint.h>
struct hs_index { uint16_t size; int16_t index[]; };
struct enc { uint16_t n; struct hs_index *search_index; uint8_t buffer[]; };
static void fill(int16_t *p, uint16_t n) {
  for (uint16_t i = 0; i < n; i++) p[i] = (int16_t)i;
}
void f(struct enc *hse) {
  struct hs_index *hsi = hse->search_index;
  int16_t *const index = hsi->index;
  fill(index, hse->n);
}
