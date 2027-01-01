// The qualified twin of ../cpp-using-enum.cpp: the same program with every
// enumerator spelled `Mode::X` and no `using enum`. Not a test on its own.

#include <print>
#include <utility>

enum class Mode { Slow = 1, Fast = 4 };

static int weight(Mode m) { return m == Mode::Fast ? 10 : 1; }

int pick(int n) {
  Mode m = Mode::Slow;
  if (n > 2)
    m = Mode::Fast;
  return weight(m) + std::to_underlying(m);
}

int main(int argc, char **) {
  std::println("{} {}", pick(argc), pick(argc + 3));
  return 0;
}
