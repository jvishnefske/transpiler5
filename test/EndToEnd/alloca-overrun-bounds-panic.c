// REQUIRES: cargo
// FR-230, the ROUNDING'S BEHAVIOR PIN. This started as the corpus
// B01_synthetic/018_stack_buffer_overflow_loop1 `bad()` path verbatim:
// `alloca(10)` for an `int *`, then ten int-sized writes -- forty bytes
// into a ten-byte object. That access is undefined C, so a differential
// test cannot run it: C owes no answer and the native side may print
// anything. The program below keeps the same allocation and the same
// copy loop, but bounds the loop by what the ten bytes actually hold
// (`10 / sizeof(int)` = 2 elements), which is the corpus case's fixed
// form and is defined C, so the native binary now runs and is diffed.
//
// What FR-230 chose for the overrun is the LOUD outcome: `ceil(10 / 4)`
// gives a `[i32; 3]` backing, so Rust's own bounds check fires on the
// first element past the rounded extent, exactly as FR-229's over-length
// byte-view read panics rather than reading stack garbage. The invariant
// is that the rounded allocation never quietly absorbs an overrun: if a
// later change rounds to something generous (a power of two, a "safety"
// pad, the requested byte count reinterpreted as elements), the backing
// grows past three elements. That extent is now pinned on the emitted
// Rust directly: the alloca's backing must be exactly `[i32; 3]`,
// zero-filled, and the pointer's storage must take that same type.
// RUN: emitrust-cc --emit=crate %s -o %t.crate --build
// RUN: FileCheck %s --check-prefix=EXTENT --input-file=%t.crate/src/main.rs
// RUN: %t.crate/target/release/alloca_overrun_bounds_panic > %t.rust.out
// RUN: clang %s -o %t.native
// RUN: %t.native > %t.native.out
// RUN: diff %t.native.out %t.rust.out
//
// EXTENT:      fn tu0_bad(
// EXTENT:      let [[BACK:v[0-9]+]]: [i32; 3] = [0; 3];
// EXTENT-NEXT: let mut {{v[0-9]+}}: [i32; 3] = [[BACK]];

#include <alloca.h>

int printf(const char *, ...);

/* `bad()` from the corpus case, seeded so nothing folds, with the copy
   bounded by the elements the ten-byte allocation can hold. */
static void bad(int seed) {
  int *data;
  data = (int *)alloca(10);
  {
    int source[10];
    int i;
    int fits = (int)(10 / sizeof(int));
    for (i = 0; i < 10; i++)
      source[i] = i * seed;
    for (i = 0; i < fits; i++)
      data[i] = source[i + 1];
    printf("%d %d\n", data[0], data[fits - 1]);
  }
}

int main(int argc, char **argv) {
  printf("before\n");
  bad(argc + 2);
  printf("after\n");
  return 0;
}
