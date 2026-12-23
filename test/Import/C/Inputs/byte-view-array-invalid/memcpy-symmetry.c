// The admitted `{int; int;}` memcpy source with ONE byte added in the
// middle: size 12, members 4 + 1 + 4 == 9. It must STOP qualifying.
#include <stdio.h>
#include <string.h>
struct Pair { int a; char pad; int b; };
static void ph(const unsigned char *p, int n) {
  for (int i = 0; i < n; i++)
    printf("%02x", p[i]);
}
int main(void) {
  struct Pair p;
  unsigned char raw[12];
  p.a = 1;
  p.pad = 2;
  p.b = 3;
  memcpy(raw, &p, sizeof(p));
  ph(raw, sizeof(raw));
  return 0;
}
