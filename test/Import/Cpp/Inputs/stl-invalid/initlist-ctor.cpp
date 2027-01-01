#include <vector>
int use(void) {
  std::vector v{1, 2, 3};
  return static_cast<int>(v.size());
}
