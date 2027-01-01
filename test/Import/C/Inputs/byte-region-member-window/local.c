// DOT root over a LOCAL byte-region struct: the region place is the
// flat byte array itself, windows are constant offsets into it.
#include <string.h>
typedef unsigned char u8;
struct B { u8 a[8]; u8 b[8]; };

static void win(u8 *p) { p[0] = 1; }

int main(void) {
  struct B s;
  // memset window at offset 0 over the 16-byte region.
  memset(s.a, 1, 8);
  // Slice ARGUMENT window of the second field: constant offset 8.
  win(s.b);
  // OFFSET spelling `s.a + 2` folds into the window cursor: 0 + 2.
  memset(s.a + 2, 0, 4);
  // Same-root cross-field memcpy: whole-region `copy_within`,
  // absolute cursors 8 (dst field) and 0 (src field).
  memcpy(s.b, s.a, 8);
  // memcmp: both windows SHARED — two shared views of one place
  // coexist.
  return memcmp(s.a, s.b, 8) & 1;
}
