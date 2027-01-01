// A reassigned global fn-ptr cannot alias: it needs a real fn_ptr global,
// and a variadic fn_ptr type has no representation (existing wording,
// reused).
#include <stdio.h>
int (*fprintfptr)(FILE *, const char *, ...) = &fprintf;
void swap(void) { fprintfptr = 0; }
int main(void) {
  fprintfptr(stdout, "%d\n", 1);
  return 0;
}
