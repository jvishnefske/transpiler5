#include <iostream>
int use(void) {
  std::cout << "caf\x{c3}\x{a9}";
  return 0;
}
