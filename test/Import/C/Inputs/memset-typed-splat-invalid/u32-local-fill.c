#include <string.h>
unsigned int f(int c) {
  unsigned int a[8];
  memset(a, c, sizeof(a));
  return a[0];
}
int main(void) { return (int)(f(3) & 1u); }
