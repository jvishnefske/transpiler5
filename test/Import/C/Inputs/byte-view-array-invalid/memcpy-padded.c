// `{char; int;}` is 8 bytes with 1 + 4 == 5 bytes of members: three
// indeterminate padding bytes at offsets 1..3, and no value the emitted
// crate could write into them is right.
#include <stdio.h>
#include <string.h>
struct Q { char c; int i; };
static void ph(const unsigned char *p, int n) {
  for (int i = 0; i < n; i++)
    printf("%02x", p[i]);
}
int main(void) {
  struct Q q;
  unsigned char raw[8];
  q.c = 1;
  q.i = 7;
  memcpy(raw, &q, sizeof(q));
  ph(raw, sizeof(raw));
  return 0;
}
