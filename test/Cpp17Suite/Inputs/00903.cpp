// Cpp17Suite 00903: frontier marker (corpus-only, no task) -- lambda with
// a by-value capture, called twice.
#include <print>

int main() {
  int base = 30;
  auto add_base = [base](int x) { return base + x; };
  std::println("{} {}", add_base(4), add_base(12));
  return 0;
}
