// RUN: split-file %s %t
// RUN: not emitrust-import-c %t/multibase.c 2>&1 | FileCheck %s --check-prefix=MULTI
// RUN: not emitrust-import-c %t/addr-of-ptr.c 2>&1 | FileCheck %s --check-prefix=ADDRPTR
// RUN: not emitrust-import-c %t/ptr-to-ptr-to-ptr.c 2>&1 | FileCheck %s --check-prefix=PTRPPP
// RUN: not emitrust-import-c %t/ptr-to-ptr-multi.c 2>&1 | FileCheck %s --check-prefix=PTRPTRMULTI
// RUN: not emitrust-import-c %t/ptr-to-ptr-copy.c 2>&1 | FileCheck %s --check-prefix=PTRPTRCOPY
// RUN: not emitrust-import-c %t/ptr-to-ptr-null.c 2>&1 | FileCheck %s --check-prefix=PTRPTRNULL
// RUN: not emitrust-import-c %t/into-global.c 2>&1 | FileCheck %s --check-prefix=GLOBAL
// RUN: not emitrust-import-c %t/null-arg.c 2>&1 | FileCheck %s --check-prefix=NULLP
// RUN: not emitrust-import-c %t/non-address.c 2>&1 | FileCheck %s --check-prefix=NONADDR
// RUN: not emitrust-import-c %t/scalar-arith.c 2>&1 | FileCheck %s --check-prefix=SCALARARITH
// RUN: not emitrust-import-c %t/cross-diff.c 2>&1 | FileCheck %s --check-prefix=CROSSDIFF
// RUN: not emitrust-import-c %t/cross-compare.c 2>&1 | FileCheck %s --check-prefix=CROSSCMP
// RUN: not emitrust-import-c %t/row-walk.c 2>&1 | FileCheck %s --check-prefix=ROWWALK
// RUN: not emitrust-import-c %t/row-diff.c 2>&1 | FileCheck %s --check-prefix=ROWDIFF
// RUN: not emitrust-import-c %t/string-literal-write.c 2>&1 | FileCheck %s --check-prefix=STRWRITE
// RUN: not emitrust-import-c %t/string-literal-write-deref.c 2>&1 | FileCheck %s --check-prefix=STRWRITEDEREF
// RUN: not emitrust-import-c %t/string-literal-multi.c 2>&1 | FileCheck %s --check-prefix=STRMULTI
// RUN: not emitrust-import-c %t/string-literal-join.c 2>&1 | FileCheck %s --check-prefix=STRJOIN
// RUN: not emitrust-import-c %t/multi-diff.c 2>&1 | FileCheck %s --check-prefix=MULTIDIFF
// RUN: not emitrust-import-c %t/multi-ordered.c 2>&1 | FileCheck %s --check-prefix=MULTIORD
// RUN: not emitrust-import-c %t/multi-arg.c 2>&1 | FileCheck %s --check-prefix=MULTIARG

// Phase-1a pointer decomposition boundaries: every pointer local must
// resolve to a region of non-escaping local objects. Each file below
// exercises one located rejection.

// The enum-of-bases model (CTS-P7) accepts a pointer rebound across
// several same-kind objects (see pointers-multi-base.c), but a region
// mixing base kinds — here a scalar and an array, whose degenerate and
// cursored decompositions cannot share one (discriminant, cursor) pair —
// keeps the join rejection naming both objects and both binding sites.
// MULTI: multibase.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: pointer 'p' would join objects 'x' and 'y' into one region
// MULTI: multibase.c:{{[0-9]+}}:{{[0-9]+}}: note: bound to 'x' here
// MULTI: multibase.c:{{[0-9]+}}:{{[0-9]+}}: note: bound to 'y' here

//--- multibase.c
int main(void) {
  int x;
  int y[4];
  int *p;
  x = 1;
  y[0] = 2;
  p = &x;
  p = y;
  return p[0];
}

// `&p` outside a second-order binding (`pp = &p` is the consumed CTS-P5
// form; see pointers-ptr-to-ptr.c) would let the pointer itself escape the
// decomposition.
// ADDRPTR: addr-of-ptr.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: taking the address of a pointer variable

//--- addr-of-ptr.c
int main(void) {
  int x = 1;
  int *p = &x;
  long a = (long)&p;
  return (int)a;
}

// A third-order pointer would need a region of second-order selections;
// only the degenerate one-cell second-order shape is modeled (CTS-P5).
// PTRPPP: ptr-to-ptr-to-ptr.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: pointer-to-pointer-to-pointer variable

//--- ptr-to-ptr-to-ptr.c
int main(void) {
  int ***ppp;
  ppp = 0;
  return ppp == 0;
}

// A second-order pointer rebound across two distinct pointer variables
// would need a real region of cursor cells with a runtime second-order
// cursor; the degenerate one-cell shape names both bindings and rejects.
// PTRPTRMULTI: ptr-to-ptr-multi.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: pointer-to-pointer 'pp' would select between pointer variables 'p' and 'q'
// PTRPTRMULTI: ptr-to-ptr-multi.c:{{[0-9]+}}:{{[0-9]+}}: note: bound to 'p' here
// PTRPTRMULTI: ptr-to-ptr-multi.c:{{[0-9]+}}:{{[0-9]+}}: note: bound to 'q' here

//--- ptr-to-ptr-multi.c
int main(void) {
  int x = 1;
  int y = 2;
  int *p = &x;
  int *q = &y;
  int **pp = &p;
  pp = &q;
  return **pp;
}

// Copying a second-order pointer would alias two selections of cursor
// cells; the degenerate shape keeps each selection static.
// PTRPTRCOPY: ptr-to-ptr-copy.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: copying a pointer-to-pointer variable

//--- ptr-to-ptr-copy.c
int main(void) {
  int x = 1;
  int *p = &x;
  int **pp = &p;
  int **qq = pp;
  return **qq;
}

// A nullable selection would need an Option over the cursor-cell region
// (the CTS-P8 discriminant one order up); outside the degenerate scope.
// PTRPTRNULL: ptr-to-ptr-null.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: null pointer constant assigned to a pointer-to-pointer variable

//--- ptr-to-ptr-null.c
int main(void) {
  int **pp = 0;
  return pp == 0;
}

// A local pointer into a global aggregate is supported (CTS-P6) for
// direct reads and writes through the staged-copy model, but passing it
// to a function stays rejected: the argument would borrow the staged
// local copy, not the global itself, so a callee that also touches the
// global would observe (or lose) the wrong values — the staged-copy
// coherence hazard.
// GLOBAL: into-global.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: passing a pointer into a global variable to a function

//--- into-global.c
static int garr[4];

static int first(int *p) { return p[0]; }

int main(void) {
  int *p = garr;
  return first(p);
}

// A null pointer constant is modeled only where the CTS-P8
// Option-of-cursor discrimination applies (pointer assignment, equality
// comparison, truth test; see pointers-null.c and
// pointers-null-invalid.c); one used as a call argument has no modeled
// consumer and stays rejected.
// NULLP: null-arg.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: null pointer constant in a pointer expression

//--- null-arg.c
int f(const int *p) { return p[0]; }
int main(void) {
  return f(0);
}

// A pointer conjured from a non-address value has no base object.
// NONADDR: non-address.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: pointer assigned a non-address value

//--- non-address.c
int main(void) {
  int x = 64;
  int *p = (int *)x;
  return *p;
}

// The address of a scalar has no elements to walk.
// SCALARARITH: scalar-arith.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: arithmetic on the address of a scalar object

//--- scalar-arith.c
int main(void) {
  int x = 1;
  int *p = &x;
  p = p + 1;
  return *p;
}

// Pointers into different objects have no defined difference in C, and
// the importer decides "same object" from the pointers' bases alone: two
// pointer parameters are two bases, so `end - begin` is refused even when
// every caller, like this one, passes two cursors into one array.
// CROSSDIFF: cross-diff.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: difference of pointers into different objects

//--- cross-diff.c
int span(const int *end, const int *begin) {
  return (int)(end - begin);
}
int main(void) {
  int a[4] = {1, 2, 3, 4};
  return span(a + 3, a);
}

// Pointers into different objects have no defined ordering in C, and the
// importer's one-cursor-per-object model refuses EVERY comparison between
// them on one path, equality included. The input uses the defined `!=`
// form, which reaches that same rejection.
// CROSSCMP: cross-compare.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: comparison of pointers into different objects

//--- cross-compare.c
int main(void) {
  int a[2];
  int b[2];
  int *q = a;
  int *r = b;
  if (q != r) {
    return 1;
  }
  return 0;
}

// A string-literal region is read-only (writing a C string literal is
// UB); any write through its pointers is rejected at the write site.
// STRWRITE: string-literal-write.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: write through a pointer to a string literal (the literal is read-only)

//--- string-literal-write.c
int main(void) {
  char *s = "hi";
  s[0] = 'H';
  return s[0];
}

// The same rejection covers a write through a copied cursor (`*q = ...`
// after `q = s`), which shares the literal's region.
// STRWRITEDEREF: string-literal-write-deref.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: write through a pointer to a string literal (the literal is read-only)

//--- string-literal-write-deref.c
int main(void) {
  char *s = "hi";
  char *q = s;
  *q++ = 'H';
  return s[0];
}

// Rebinding one pointer across two distinct literals would need a
// multi-base region (CTS-P7 territory) and stays rejected.
// STRMULTI: string-literal-multi.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: pointer bound to multiple string literals

//--- string-literal-multi.c
int main(void) {
  char *s = "hi";
  s = "bye";
  return s[0];
}

// A pointer cannot range over both a string literal and an object; the
// diagnostic names both bindings.
// STRJOIN: string-literal-join.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: pointer 's' would join a string literal and object 'buf' into one region
// STRJOIN: string-literal-join.c:{{[0-9]+}}:{{[0-9]+}}: note: bound to a string literal here
// STRJOIN: string-literal-join.c:{{[0-9]+}}:{{[0-9]+}}: note: bound to 'buf' here

//--- string-literal-join.c
int main(void) {
  char buf[4];
  char *s = "hi";
  s = buf;
  return s[0];
}

// Walking a row pointer (`char (*)[4]`) would need a row-scaled cursor
// step; the flat row-major cursor only implements the subscript and
// address-of forms (CTS-P scope).
// ROWWALK: row-walk.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: arithmetic on a pointer to an array

//--- row-walk.c
int main(void) {
  char arr[2][4];
  char (*p)[4];
  p = arr;
  arr[0][0] = 1;
  p++;
  return p[0][0];
}

// A difference of row pointers would need a row-scaled division of the
// flat cursors (CTS-P scope).
// ROWDIFF: row-diff.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: arithmetic on a pointer to an array

//--- row-diff.c
int main(void) {
  char arr[2][4];
  char (*p)[4];
  char (*r)[4];
  p = arr;
  r = arr;
  arr[0][0] = 1;
  return (int)(p - r);
}

// A multi-base pointer (CTS-P7) may designate different objects at
// runtime, so no static cursor difference exists (C defines pointer
// difference only within one object).
// MULTIDIFF: multi-diff.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: difference of pointers bound to multiple objects

//--- multi-diff.c
int main(void) {
  int a[2];
  int b[2];
  int *p;
  int *q;
  a[0] = 1;
  b[0] = 2;
  p = a;
  q = b;
  p = q;
  return (int)(q - p);
}

// Same-region equality on multi-base pointers compares (discriminant,
// cursor) pairs, but ordering is only defined within one object and
// stays rejected.
// MULTIORD: multi-ordered.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: ordered comparison of pointers bound to multiple objects

//--- multi-ordered.c
int main(void) {
  int a[2];
  int b[2];
  int *p;
  int *q;
  a[0] = 1;
  b[0] = 2;
  p = a;
  q = b;
  p = q;
  if (p < q) {
    return 1;
  }
  return 0;
}

// A slice parameter carries no enum-of-bases discriminant, so passing a
// multi-base pointer onward would erase which object it designates.
// MULTIARG: multi-arg.c:{{[0-9]+}}:{{[0-9]+}}: error: unsupported: passing a pointer bound to multiple objects to a function

//--- multi-arg.c
static int first(int *s) { return s[0]; }
int main(void) {
  int a[2];
  int b[2];
  int *p;
  a[0] = 1;
  b[0] = 2;
  p = a;
  p = b;
  return first(p);
}
