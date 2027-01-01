#include <utility>
enum class E : long long { A = 1, B = 2 };
int f2(void) { E e = E::B; return static_cast<int>(std::to_underlying(e)); }
