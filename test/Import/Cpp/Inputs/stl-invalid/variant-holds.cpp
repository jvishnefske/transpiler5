#include <variant>
int use(void) {
  std::variant<int, double> v = 1;
  bool h = std::holds_alternative<int>(v);
  return (int)h;
}
