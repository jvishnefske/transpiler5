// `L` selects `long double`, which is x87 80-bit on this target: there is no
// Rust type that holds it, let alone a correctly-rounded parser for it, so
// it stays refused even though `%Lf` is spelled like the admitted family.
#include <stdio.h>
int main(void) {
  long double v = 0;
  scanf("%Lf", &v);
  return (int)v;
}
