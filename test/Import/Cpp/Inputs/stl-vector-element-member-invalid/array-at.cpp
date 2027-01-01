#include <array>
struct P {
  int x;
};
void use(std::array<P, 2> &a, int n) { a.at(1).x = n; }
