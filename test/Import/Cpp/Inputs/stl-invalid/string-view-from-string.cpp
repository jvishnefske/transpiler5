#include <string>
#include <string_view>
int use(void) {
  std::string s = "hi";
  std::string_view sv = s;
  return static_cast<int>(sv.size());
}
