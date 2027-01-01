#include <map>
int use(void) {
  std::map<int, int> m;
  m.emplace(1, 2);
  return 0;
}
