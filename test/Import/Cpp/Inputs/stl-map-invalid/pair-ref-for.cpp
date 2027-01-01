#include <map>
int use(void) {
  std::map<int, int> m;
  m[1] = 2;
  for (const auto &kv : m) {
    (void)kv.first;
  }
  return 0;
}
