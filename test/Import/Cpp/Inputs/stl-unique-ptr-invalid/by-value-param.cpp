#include <memory>
int use(std::unique_ptr<int> p) { return p ? *p : 0; }
