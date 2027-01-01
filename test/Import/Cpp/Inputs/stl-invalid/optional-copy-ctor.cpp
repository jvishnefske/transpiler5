#include <optional>
int use(void) {
  std::optional<int> a;
  std::optional<int> b = a;
  return b.value_or(0);
}
