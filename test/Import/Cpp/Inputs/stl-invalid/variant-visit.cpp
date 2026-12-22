#include <variant>
int use(void) {
  std::variant<int, double> v = 1;
  std::visit([](auto) { /* the visit itself is the rejected construct */ }, v);
  return 0;
}
