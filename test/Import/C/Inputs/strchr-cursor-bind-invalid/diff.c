#include <string.h>
int main(void) {
  char a[8] = "ab";
  char *p = strchr(a, 'a');
  return (int)(p - a);
}
