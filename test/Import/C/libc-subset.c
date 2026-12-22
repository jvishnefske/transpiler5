// RUN: split-file %s %t
// RUN: emitrust-import-c %t/subset.c | FileCheck %S/Inputs/libc-subset.c.checks
// RUN: emitrust-import-c %t/user-abs.c | FileCheck %S/Inputs/libc-subset.c.checks --check-prefix=USERABS
// RUN: emitrust-import-c %t/user-atoi.c | FileCheck %S/Inputs/libc-subset.c.checks --check-prefix=USERATOI

// C99-48: the curated stdlib/string/math additions to the hosted libc
// subset. Every intercept is by name and definition-less only: abs/labs
// lower to wrapping_abs (the INT_MIN wrap deterministically refines C's
// UB), atoi parses the argument's char region through the
// `__emitrust_atoi` helper with C's exact semantics, statement-position
// exit lowers to std::process::exit, memmove shares memcpy's lowering
// (distinct regions never overlap; the same-object shape is copy_within,
// which IS memmove), and the IEEE-exact fabs/sqrt/floor/ceil lower to
// the matching f64 methods. A user-defined function of any curated name
// stays an ordinary imported call.

//--- subset.c
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int main(void) {
  char buf[8];
  char num[8] = " -42x";


  // memmove between distinct regions takes the memcpy helper (distinct
  // char regions can never overlap).
  strcpy(buf, "abcdef");
  memmove(buf, "XY", 2);

  // Same-object memmove borrows the whole array once and copies through
  // copy_within (exactly memmove's overlap-correct semantics).
  memmove(&buf[1], buf, 3);

  // abs/labs onto wrapping_abs at the C types' widths.
  int a = abs(-5);
  long b = labs(-6L);

  // atoi over a char-array region: shared byte slice into the helper.
  int n = atoi(num);
  // atoi of a string literal reads the literal's read-only backing.
  int m = atoi("17");

  // The IEEE-exact <math.h> functions onto their f64 methods.
  double d = fabs(-2.5) + sqrt(2.0) + floor(1.7) + ceil(1.2);

  printf("%s %d %ld %d %d %f\n", buf, a, b, n, m, d);

  // Statement-position exit terminates with C's status semantics.
  exit(3);
}
// The atoi helper is emitted once per module, after all imported items.

//--- user-abs.c
// A project-supplied abs is NOT intercepted: the call imports as an
// ordinary func.call to the user definition.
int abs(int x) { return x < 0 ? -x : x; }
int main(void) {
  return abs(-3) - 3;
}

//--- user-atoi.c
// A project-supplied atoi is NOT intercepted either (any signature; the
// hosted parse applies only when no definition exists).
int atoi(int x) { return x + 1; }
int main(void) {
  return atoi(41) - 42;
}
