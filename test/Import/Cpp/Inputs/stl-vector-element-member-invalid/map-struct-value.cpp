#include <map>
struct P {
  int x;
};
void use(int n) {
  std::map<int, P> m;
  m[1].x = n;
}
