#include <memory>
void use(int a) { auto p = std::make_unique<int>(a); std::unique_ptr<int> q = std::move(p); }
