#include <memory>
void use(int a) { auto p = std::make_unique<const int>(a); }
