#include <string.h>
int main(void) {
  char a[8] = "a,b";
  strtok(a, ",");
  return 0;
}
