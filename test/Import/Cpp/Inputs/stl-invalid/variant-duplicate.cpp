#include <variant>
int use(void) {
  std::variant<int, int> d;
  return static_cast<int>(d.index());
}
