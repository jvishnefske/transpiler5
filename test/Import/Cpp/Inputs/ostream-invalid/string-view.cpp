#include <iostream>
#include <string_view>
int use(void) {
  std::string_view sv = "abc";
  std::cout << sv;
  return 0;
}
