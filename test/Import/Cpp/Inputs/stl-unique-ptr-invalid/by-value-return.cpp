#include <memory>
std::unique_ptr<int> use(int a) { return std::make_unique<int>(a); }
