#include <memory>
void sink(int);
void use(int a) { sink(*std::make_unique<int>(a)); }
