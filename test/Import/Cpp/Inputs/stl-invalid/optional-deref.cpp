#include <optional>
int use(void) {
  std::optional<int> a;
  *a;
  return 0;
}
