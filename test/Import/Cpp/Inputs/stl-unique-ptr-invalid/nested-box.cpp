#include <memory>
void use(void) { std::unique_ptr<std::unique_ptr<int>> p; }
