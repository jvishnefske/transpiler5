#include <string.h>
int main(void) {
  char a[8] = "ab";
  strcpy(a, &a[1]);
  return 0;
}
