#include "ns.h"
int from_a(int x) {
  ns::Box b;
  b.v = x;
  return b.get();
}
