#include <memory>
struct Seeded { int a = 7; };
void use(void) { auto p = std::make_unique<Seeded>(); }
