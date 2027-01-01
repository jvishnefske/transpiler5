#include <stdio.h>
#include <string.h>
int gx = 7;
static void ph(const unsigned char *p, int n) {
  for (int i = 0; i < n; i++)
    printf("%02x", p[i]);
}
int main(void) {
  unsigned char raw[4];
  memcpy(raw, &gx, sizeof(gx));
  ph(raw, sizeof(raw));
  return 0;
}
