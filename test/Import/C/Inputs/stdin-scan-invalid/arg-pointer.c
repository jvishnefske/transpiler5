#include <stdio.h>
int main(void) {
  int x = 0;
  int *p = &x;
  scanf("%d", p);
  return *p;
}
