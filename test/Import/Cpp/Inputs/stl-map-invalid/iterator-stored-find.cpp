#include <map>
int use(void) {
  std::map<int, int> m;
  auto it = m.find(1);
  return it != m.end();
}
