#include <memory>
void sink(int);
void use(int a) { auto p = std::make_unique<int>(a); sink(*std::move(p)); }
