#include <string.h>
float f(void) {
  float a[8];
  memset(a, 0x00, sizeof(a));
  return a[0];
}
int main(void) { return (int)f(); }
