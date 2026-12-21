#include <stdlib.h>
#include <string.h>
struct N { int k; int v; };
int f(void) {
  int s = 0;
  for (int i = 0; i < 2; ++i) {
    struct N *node = (struct N *)malloc(sizeof(struct N));
    memset(node, 0, sizeof *node);
    node->k = i;
    s += node->k;
    free(node);
  }
  return s;
}
