#include <locale.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

int main(void) {
  char text[16] = "hello world";

  // The f32 math forms take the SAME dispatch the f64 ones take, one
  // width down -- an `f32::` opaque callee over an f32 operand, no
  // widening to f64 and back (which would double-round).
  float f = sqrtf(2.0f) + fabsf(-1.5f) + floorf(1.7f) + ceilf(1.2f);

  // atof takes a shared byte slice into the prefix-parsing helper and
  // yields an f64, exactly as atoi does at i32.
  double d = atof("3.5xyz");

  // strcspn/strspn: two SHARED borrows (so the same object may appear
  // twice) into an i64-counting helper, then a cast to C's size_t.
  size_t a = strcspn(text, " ");
  size_t b = strspn(text, "hel");

  // div builds the ISO { quot, rem } struct as a place plus two member
  // assignments -- the dialect has no struct-VALUE op -- from the very
  // same divsi/remsi a written `/` and `%` lower to. Both operands are
  // read ONCE and shared by the two arithmetic ops.
  div_t q = div(7, 2);

  printf("%.9g %zu %zu %d %d %f\n", (double)f, a, b, q.quot, q.rem, d);
  return 0;
}
