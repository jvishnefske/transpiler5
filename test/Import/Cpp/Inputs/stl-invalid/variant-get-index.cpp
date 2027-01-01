#include <variant>
int use(void) {
  std::variant<int, double> v = 1;
  int g = std::get<0>(v);
  return g;
}
