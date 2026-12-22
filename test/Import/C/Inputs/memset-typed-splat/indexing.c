#include <string.h>
#include <stdint.h>

/* heatshrink_encoder.c do_indexing, minimized (FR-96's residual
   micro-front): a LOCAL `int16_t last[256]` memset to 0xFF and read
   back through typed indexing. Library TU (no main). */
int16_t probe(void) {
  int16_t last[256];
  memset(last, 0xFF, sizeof(last));
  last[3] = 7;
  return last[3];
}
