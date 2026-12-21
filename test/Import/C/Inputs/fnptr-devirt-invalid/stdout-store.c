// Storing `stdout` into a FILE* variable stays rejected (existing
// wording, reused).
#include <stdio.h>
int main(void) {
  const FILE *g = stdout;
  (void)g;
  return 0;
}
