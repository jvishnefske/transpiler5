// A count that is not the whole object image: the scatter has no windowed
// form, so it declines and the source resolution's own rejection stands.
#include <stdio.h>
#include <string.h>
static void ph(const unsigned char *p, int n) {
  for (int i = 0; i < n; i++)
    printf("%02x", p[i]);
}
int main(void) {
  int x = 7;
  unsigned char raw[4];
  raw[0] = 0;
  raw[1] = 0;
  raw[2] = 0;
  raw[3] = 0;
  memcpy(raw, &x, 2);
  ph(raw, sizeof(raw));
  return 0;
}
