// The image does not fit. Emitting it would put constant out-of-range
// indices in the crate, which rustc rejects outright -- silently
// unbuildable is worse than located.
#include <stdio.h>
#include <string.h>
static void ph(const unsigned char *p, int n) {
  for (int i = 0; i < n; i++)
    printf("%02x", p[i]);
}
int main(void) {
  long long x = 7;
  unsigned char raw[4];
  memcpy(raw, &x, sizeof(raw));
  ph(raw, sizeof(raw));
  return 0;
}
