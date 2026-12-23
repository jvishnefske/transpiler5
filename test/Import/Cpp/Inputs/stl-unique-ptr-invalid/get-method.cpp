#include <memory>
void use(int a) { auto p = std::make_unique<int>(a); const int *q = p.get(); (void)q; }
