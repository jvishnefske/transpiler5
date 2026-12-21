#include <stdio.h>
int main(void) {
  const char *const fmt = "%d";
  int x = 0;
  scanf(fmt, &x);
  return x;
}
