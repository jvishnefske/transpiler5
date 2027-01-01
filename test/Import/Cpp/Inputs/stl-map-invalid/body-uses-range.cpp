#include <map>
int use(void) {
  std::map<int, int> m;
  m[1] = 2;
  for (auto [k, v] : m) {
    (void)k;
    (void)v;
    (void)m.size();
  }
  return 0;
}
