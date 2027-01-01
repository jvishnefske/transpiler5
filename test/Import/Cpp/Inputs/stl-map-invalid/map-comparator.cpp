#include <map>
#include <functional>
int use(void) {
  std::map<int, int, std::greater<int>> m;
  return 0;
}
