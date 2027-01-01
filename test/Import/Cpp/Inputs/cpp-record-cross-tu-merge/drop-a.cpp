#include "drop.h"
int use_k1(int x) {
  Keeper k;
  k.v = x + 3;
  return k.get();
}
