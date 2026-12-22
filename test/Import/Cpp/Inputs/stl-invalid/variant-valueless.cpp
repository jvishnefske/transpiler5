#include <variant>
int use(void) {
  std::variant<int, double> v = 1;
  bool b = v.valueless_by_exception();
  return (int)b;
}
