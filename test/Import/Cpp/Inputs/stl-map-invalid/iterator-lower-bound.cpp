#include <map>
int use(void) {
  std::map<int, int> m;
  m.lower_bound(1);
  return 0;
}
