#include <map>
int use(void) {
  std::map<int, int> m;
  m.swap(m);
  return 0;
}
