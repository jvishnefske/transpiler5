#include <array>
struct P {
  int x;
};
int use(std::array<P, 2> &a) { return a.at(1).x; }
