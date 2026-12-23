#include <optional>
int use(void) {
  std::optional<int> a;
  a.value();
  return 0;
}
