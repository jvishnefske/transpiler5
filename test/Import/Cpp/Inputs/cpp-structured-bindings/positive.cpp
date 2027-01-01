
#include <utility>
#include <array>

struct Dim {
  int w;
  int h;
};

int over_struct(void) {
  Dim d;
  d.w = 12;
  d.h = 5;
  auto [w, h] = d;
  return w * h;
}

int over_pair(void) {
  std::pair<int, int> p(6, 9);
  auto [q, r] = p;
  return q + r;
}

int over_array(void) {
  std::array<int, 3> a = {7, 21, 35};
  auto [x, y, z] = a;
  return x + y + z;
}
