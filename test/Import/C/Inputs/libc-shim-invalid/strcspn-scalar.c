#include <string.h>
int main(void) {
  char c = 'x';
  return (int)strcspn(&c, "x");
}
