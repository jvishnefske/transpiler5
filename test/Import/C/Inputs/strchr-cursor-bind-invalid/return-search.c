#include <string.h>
const char *find(const char *s, int c) { return strchr(s, c); }
int main(void) {
  char a[8] = "ab";
  return find(a, 'a') == 0;
}
