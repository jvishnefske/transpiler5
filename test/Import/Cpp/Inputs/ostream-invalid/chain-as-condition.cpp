#include <iostream>
int use(int n) {
  while (std::cout << n) {
    if (--n <= 0)
      break;
  }
  return 0;
}
