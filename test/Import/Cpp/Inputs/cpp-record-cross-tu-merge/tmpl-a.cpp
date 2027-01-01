#include "tmpl.h"
int from_a(int x) {
  Box b(x);
  return b.get();
}
