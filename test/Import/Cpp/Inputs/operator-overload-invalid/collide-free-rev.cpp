// Scoped-enum operands, for the reason given in collide-free.cpp.
#include <utility>
enum class S : int { Zero = 0, One = 1 };
bool operator==(S a, int b) { return std::to_underlying(a) == b; }
bool op_eq(S a, S b) { return a == b; }
int use(int n) {
  return op_eq(static_cast<S>(n), S::One) ? 1 : 0;
}
