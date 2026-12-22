// THE MISCOMPILE GATE: the slice-param root walks between the tail-local
// binding and its use; following the moved cursor would silently retarget
// `data`, so the shape must NEVER import (regression pin, fr98-f5).
#include <stdint.h>
struct enc { uint16_t n; uint8_t buffer[]; };
static uint16_t get_off(const struct enc *hse) { (void)hse; return 4; }
void f(struct enc *hse) {
  uint8_t *const data = hse->buffer;
  hse++;
  const uint16_t off = get_off(hse);
  data[0] = (uint8_t)off;
}
