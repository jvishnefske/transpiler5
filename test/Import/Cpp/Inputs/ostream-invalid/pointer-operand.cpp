#include <iostream>
int use(int a) {
  const void *p = &a;
  std::cout << p;
  return 0;
}
