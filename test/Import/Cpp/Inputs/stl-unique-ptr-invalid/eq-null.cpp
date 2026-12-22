#include <memory>
#include <print>
void use(int a) { auto p = std::make_unique<int>(a); std::println("{}", (int)(p == nullptr)); }
