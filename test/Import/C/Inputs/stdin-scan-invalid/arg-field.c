#include <stdio.h>
struct pt {
  int x;
};
int main(void) {
  struct pt p;
  scanf("%d", &p.x);
  return p.x;
}
