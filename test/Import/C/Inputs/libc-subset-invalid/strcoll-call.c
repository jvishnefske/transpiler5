#include <string.h>
int main(void) {
  const char a[8] = "a,b";
  return strcoll(a, ",") > 0;
}
