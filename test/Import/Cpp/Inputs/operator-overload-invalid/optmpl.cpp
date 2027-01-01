#include <utility>
enum class B : int { Three = 3 };
template <typename T> bool operator==(B a, T b) { return std::to_underlying(a) == b; }
int use(int n) {
  B a = B::Three;
  return (a == n) ? 1 : 0;
}
