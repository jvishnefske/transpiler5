#include <utility>
enum class G : unsigned int { GA = 1, GB = 2 };
int g2(void) { G e = G::GB; return static_cast<int>(std::to_underlying(e)); }
