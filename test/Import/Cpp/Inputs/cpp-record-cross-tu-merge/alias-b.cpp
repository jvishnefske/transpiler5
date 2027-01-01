#include "alias.h"
int use_a(int);
int main(int argc, char **) {
  Box b(static_cast<signed char>(argc));
  return static_cast<int>(b.get()) + use_a(argc);
}
