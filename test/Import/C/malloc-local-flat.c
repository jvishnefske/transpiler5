// RUN: emitrust-import-c %s | FileCheck %S/Inputs/malloc-local-flat.c.checks

// W4.2e Part A: a constant-size heap allocation bound to a LOCAL pointer
// decomposes against a synthesized MUTABLE backing array plus an i64
// cursor cell — the writable, function-scope analog of a string-literal
// region. `malloc(cap * sizeof(int))` folds its size through the
// foldable-local resolver (`cap` is an automatic local, never reassigned
// nor address-taken, so it folds to its initializer), yielding a
// `[CAP x i32]` backing. Subscripts read and write the backing directly;
// `free` of the pointer is a no-op (the backing drops at scope end).

#include <stdlib.h>

int flat(void) {
  int cap = 4;
  int *p = malloc(cap * sizeof(int));
  p[0] = 7;
  int r = p[0];
  free(p);
  return r;
}
// The cursor cell (i64) and the mutable backing array are synthesized at
// entry; the cursor initializes to 0 (the base of a fresh allocation).
// A write through the pointer subscripts the mutable backing and assigns.
// A read subscripts the same backing and loads.
// `free(p)` emits no deallocation — no call to a `free` symbol survives.

// A `calloc`-bound local decomposes the same way, and the constant count
// times element size folds to the backing extent.
int calloc_flat(void) {
  int *p = calloc(3, sizeof(int));
  p[2] = 5;
  int r = p[2];
  free(p);
  return r;
}
