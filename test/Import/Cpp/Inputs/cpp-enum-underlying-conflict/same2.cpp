#include <utility>
enum class H : unsigned int { HA = 1, HB = 2 };
int h2(void) { H e = H::HB; return static_cast<int>(std::to_underlying(e)); }
