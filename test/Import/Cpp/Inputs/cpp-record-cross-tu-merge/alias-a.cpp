#include "alias.h"
int use_a(int x) {
  Box b(static_cast<char>(x));
  return static_cast<int>(b.get());
}
