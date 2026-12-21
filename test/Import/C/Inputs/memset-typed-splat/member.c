#include <string.h>
#include <stdint.h>

struct S {
  int16_t last[256];
  uint16_t w[4];
  unsigned int n;
};

void touch(struct S *s) {
  /* ARROW root: i16 member array, 0xFF, sizeof count — the FR-74/86
     member interception feeds the same gated fill image as a local. */
  memset(s->last, 0xFF, sizeof(s->last));
  /* ARROW root: u16 member, 0xFF = 65535u16. */
  memset(s->w, 0xFF, sizeof(s->w));
}

int main(void) {
  struct S s;
  /* DOT root over the local struct: 0xAB, partial count 8 (four
     elements of the 256). */
  memset(s.last, 0xAB, 8);
  s.n = 0u;
  touch(&s);
  return (int)(s.last[0] & 1);
}
