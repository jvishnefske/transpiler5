#include <utility>
enum class H : unsigned int { HA = 1, HB = 2 };
int h1(void) { H e = H::HA; return static_cast<int>(std::to_underlying(e)); }
