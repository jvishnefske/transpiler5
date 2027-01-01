// The operands are a scoped enum: an operator over a class operand would
// belong inside the class as a hidden friend (cpp:S2807), and the
// collision under test is a spelling one, independent of the operand type.
#include <utility>
enum class S : int { Zero = 0, One = 1 };
bool op_eq(S a, S b) { return a == b; }
bool operator==(S a, int b) { return std::to_underlying(a) == b; }
int use(int n) {
  return op_eq(static_cast<S>(n), S::One) ? 1 : 0;
}
