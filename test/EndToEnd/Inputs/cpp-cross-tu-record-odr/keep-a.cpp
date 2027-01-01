#include "keep.h"
int use_k1(int x) {
  Keeper k;
  k.v = x + 3;
  std::println("k1 {}", k.get());
  return k.get();
}
