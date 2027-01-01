#include "plain.h"
int from_a(int x) {
  Box b;
  b.v = x;
  return b.get();
}
