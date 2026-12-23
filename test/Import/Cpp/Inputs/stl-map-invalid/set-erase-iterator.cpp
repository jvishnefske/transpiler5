#include <set>
int use(void) {
  std::set<int> s;
  s.insert(1);
  s.erase(s.begin());
  return 0;
}
