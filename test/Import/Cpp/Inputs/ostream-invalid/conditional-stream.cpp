#include <iostream>
int use(int a) {
  (a > 1 ? std::cout : std::cerr) << 1;
  return 0;
}
