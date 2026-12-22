#include "drop.h"
int use_k1(int);
int main(int argc, char **argv) {
  Keeper k;
  k.v = argc + 8;
  return k.get() + use_k1(argc);
}
