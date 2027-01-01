#include <map>
struct S {
  std::map<int, int> m;
};
int use(void) {
  S s;
  return 0;
}
