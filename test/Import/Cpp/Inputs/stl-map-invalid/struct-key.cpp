#include <compare>
#include <map>
struct K {
  int a;
  friend auto operator<=>(const K &, const K &) = default;
};
int use(void) {
  std::map<K, int> m;
  return static_cast<int>(m.size());
}
