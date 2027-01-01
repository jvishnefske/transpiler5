#include <memory>
void use(int a) { auto p = std::make_unique<int>(a); auto q = std::make_unique<int>(a); q = std::move(p); }
