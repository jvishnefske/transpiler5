// scanf is variadic, so no implicit conversion ever repairs a mismatch: a
// `double *` passed to `%f` would have glibc write four bytes into an eight
// byte object in C too.
#include <stdio.h>
int main(void) {
  double v = 0;
  scanf("%f", &v);
  return (int)v;
}
