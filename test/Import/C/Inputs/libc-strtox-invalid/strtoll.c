// THE FAMILY BOUNDARY. strtoll/strtoull/strtoimax/strtof/strtold are NOT
// admitted, and that is a decision rather than an oversight: each needs
// its own saturation constants or its own float width, and an unverified
// alias onto the long/double helpers would be exactly the silent
// divergence rung 1 exists to avoid. They keep the system-header refusal,
// which also keeps their `libc:<name>` census tag intact so a later
// increment can still find them.
#include <stdio.h>
#include <stdlib.h>
int main(void) {
  char buf[8] = "42";
  long long v = strtoll(buf, NULL, 10);
  printf("%lld\n", v);
  return 0;
}
