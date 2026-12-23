#include <string>
#include <variant>
int use(void) {
  std::variant<int, std::string> s;
  return 0;
}
