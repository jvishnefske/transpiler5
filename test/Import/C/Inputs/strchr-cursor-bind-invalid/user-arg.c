#include <string.h>
static int use(const char *s) { return s ? 1 : 0; }
int main(void) {
  char a[8] = "ab";
  const char *p = strchr(a, 'a');
  return use(p);
}
