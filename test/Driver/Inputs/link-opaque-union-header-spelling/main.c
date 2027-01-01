#include "h.h"
int printf(const char *, ...);
int main(int argc, char **argv) {
  struct Node n;
  n.type = argc;
  printf("%d %d\n", use_a(&n), use_b(&n));
  return 0;
}
