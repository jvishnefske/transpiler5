#include <memory>
void use(int a) { auto p = std::make_unique<int>(a); p.reset(new int(a)); }
