#include <utility>
enum class G : int { GA = 1, GB = 2 };
int g1(void) { G e = G::GA; return static_cast<int>(std::to_underlying(e)); }
