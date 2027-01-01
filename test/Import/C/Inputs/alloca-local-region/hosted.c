#include <alloca.h>
#include <stdlib.h>

// The corpus shape (B01_synthetic/018_stack_buffer_overflow_loop1 `good()`):
// declare, null, allocate, fill, read.
int stack_buffer(void) {
  int *data;
  data = NULL;
  data = (int *)alloca(10 * sizeof(int));
  for (int i = 0; i < 10; i++)
    data[i] = i * i;
  return data[3];
}

// A NON-nullable allocation-backed region materializes NO flag cell and no
// assert: the discriminant is state only a null-receiving region pays for.
// This is what keeps every pre-FR-230 malloc lowering byte-identical.
int no_null_no_flag(void) {
  int *p = (int *)alloca(4 * sizeof(int));
  p[0] = 1;
  return p[0];
}
