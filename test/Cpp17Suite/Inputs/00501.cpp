// Cpp17Suite 00501: task-005 target -- std::pair<int, int> construction
// and .first/.second read + write (through a reference to the pair).

#include <utility>
#include <print>

static void bump(std::pair<int, int> &p) {
  p.first += 2;
  p.second = p.second + p.first;
}

int main() {
  std::pair<int, int> p(3, 40);
  bump(p);
  auto [first, second] = p;
  std::println("{} {}", first, second);
  return 0;
}
