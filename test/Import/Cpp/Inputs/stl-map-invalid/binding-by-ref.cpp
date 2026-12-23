#include <map>
int use(void) {
  std::map<int, int> m;
  m[1] = 2;
  for (const auto &[k, v] : m) {
    (void)k;
    (void)v;
  }
  return 0;
}
