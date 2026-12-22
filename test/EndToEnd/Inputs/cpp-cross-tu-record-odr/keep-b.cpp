#include "keep.h"
int use_k2(int x) {
  Keeper k;
  k.v = x + 8;
  std::println("k2 {}", k.get());
  return k.get();
}
