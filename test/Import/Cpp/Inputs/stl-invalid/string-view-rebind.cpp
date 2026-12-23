#include <string_view>
int use(void) {
  std::string_view sv = "abc";
  sv = "other";
  return 0;
}
