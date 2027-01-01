#include <variant>
int use(void) {
  std::variant<int, double, char> t;
  return static_cast<int>(t.index());
}
