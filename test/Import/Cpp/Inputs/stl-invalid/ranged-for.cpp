#include <vector>
int use(void) {
  std::vector<int> v;
  int total = 0;
  for (int x : v) {
    v.push_back(x);
    total += x;
  }
  return total;
}
