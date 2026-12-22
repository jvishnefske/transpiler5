// Cpp17Suite 00602: task-006 target (R1 probe) -- structured bindings
// over a user struct's public fields.
#include <print>

struct Dim {
  int w;
  int h;
};

int main() {
  Dim d;
  d.w = 12;
  d.h = 5;
  auto [w, h] = d;
  std::println("{} {} {}", w, h, w * h);
  return 0;
}
