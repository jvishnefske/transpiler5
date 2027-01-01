#include <memory>
#include <print>
void use(int a) { auto p = std::make_unique<int>(a); if (!p) std::println("y"); }
