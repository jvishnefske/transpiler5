#include <memory>
#include <array>
void use(void) { std::array<std::unique_ptr<int>, 2> a; }
