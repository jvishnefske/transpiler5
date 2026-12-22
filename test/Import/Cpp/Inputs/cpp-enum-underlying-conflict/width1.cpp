#include <utility>
enum class E : int { A = 1, B = 2 };
int f1(void) { E e = E::A; return static_cast<int>(std::to_underlying(e)); }
