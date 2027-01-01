#include <map>
int use(void) {
  std::map<int, int> m;
  m[1] = 2;
  m.at(1)++;
  return 0;
}
