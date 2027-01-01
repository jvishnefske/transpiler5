// With a valid devirtualized fprintfptr call in the SAME TU, `stdout`
// passed to a user function (outside the swallowed slot) stays rejected
// at the use site (existing wording, reused).
#include <stdio.h>
int (*fprintfptr)(FILE *, const char *, ...) = &fprintf;
void take(const FILE *f) { (void)f; }
int main(void) {
  fprintfptr(stdout, "%d\n", 1);
  take(stdout);
  return 0;
}
