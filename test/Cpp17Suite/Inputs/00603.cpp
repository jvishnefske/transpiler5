// Cpp17Suite 00603: task-006 target (R1 probe) -- structured bindings
// over std::array (the tuple-like protocol route).

#include <array>
#include <print>

int main() {
  std::array<int, 3> a = {7, 21, 35};
  auto [x, y, z] = a;
  std::println("{} {} {}", x, y, z);
  return 0;
}
