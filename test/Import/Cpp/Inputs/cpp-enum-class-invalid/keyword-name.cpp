#include <utility>
enum class match { First, Second };
int use(match m) {
  return std::to_underlying(m);
}
