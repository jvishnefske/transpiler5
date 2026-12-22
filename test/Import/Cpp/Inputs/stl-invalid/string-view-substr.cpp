#include <string_view>
int use(void) {
  std::string_view sv = "abc";
  sv.substr(1);
  return 0;
}
