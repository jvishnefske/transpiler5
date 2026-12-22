#include <memory>
struct Free { void operator()(const int *p) const { (void)p; } };
void use(void) { std::unique_ptr<int, Free> p; }
