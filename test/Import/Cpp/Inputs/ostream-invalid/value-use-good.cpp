#include <iostream>
int use(void) {
  int x = (std::cout << 1).good();
  return x;
}
