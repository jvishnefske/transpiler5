#include <iostream>
int use(void) {
  const std::ostream &o = std::cout;
  (void)o;
  return 0;
}
