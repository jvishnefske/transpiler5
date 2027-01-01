#include <memory>
void use(int a) { { auto p = std::make_unique<int>(a); } (void)a; }
