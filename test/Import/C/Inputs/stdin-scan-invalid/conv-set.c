#include <stdio.h>
int main(void) {
  char b[8];
  scanf("%[abc]", b);
  return b[0];
}
