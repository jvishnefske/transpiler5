// `l` is admitted ONLY as the float family's `double` selector; before any
// other conversion it is the same length-modifier rejection as before.
#include <stdio.h>
#include <wchar.h>
int main(void) {
  wchar_t w = 0;
  scanf("%lc", &w);
  return (int)w;
}
