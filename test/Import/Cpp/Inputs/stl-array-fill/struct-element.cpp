#include <array>

struct P {
  int x;
};

struct Pair {
  std::array<P, 2> items;
};

void reset(Pair *pair, P seed) { pair->items.fill(seed); }
