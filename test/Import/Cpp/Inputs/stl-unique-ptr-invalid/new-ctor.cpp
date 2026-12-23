#include <memory>
void use(int a) { std::unique_ptr<int> p(new int(a)); }
