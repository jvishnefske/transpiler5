#include <memory>
#include <utility>
void use(void) { std::pair<int, std::unique_ptr<int>> p; }
