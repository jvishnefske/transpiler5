#include <memory>
void use(int a) { auto p = std::make_unique<int>(a); int *q = p.release(); std::unique_ptr<int> back(q); }
