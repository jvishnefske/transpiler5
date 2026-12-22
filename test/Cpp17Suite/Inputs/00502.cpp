// Cpp17Suite 00502: task-005 target -- std::pair returned by value from a
// function (probes the MaterializeTemporaryExpr path on the returned
// temporary that the task-005 spike must clear).

#include <utility>
#include <print>

std::pair<int, int> divmod(int num, int den) {
  return std::pair<int, int>(num / den, num % den);
}

int main() {
  auto [quot, rem] = divmod(17, 5);
  std::println("{} {}", quot, rem);
  return 0;
}
