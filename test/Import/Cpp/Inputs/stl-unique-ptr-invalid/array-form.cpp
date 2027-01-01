#include <memory>
void use(void) { auto p = std::make_unique<int[]>(4); }
