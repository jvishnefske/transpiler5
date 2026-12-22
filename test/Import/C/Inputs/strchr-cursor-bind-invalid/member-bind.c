#include <string.h>
struct holder {
  char *p;
};
int main(void) {
  char a[8] = "ab";
  struct holder h;
  h.p = strchr(a, 'a');
  return h.p == 0;
}
