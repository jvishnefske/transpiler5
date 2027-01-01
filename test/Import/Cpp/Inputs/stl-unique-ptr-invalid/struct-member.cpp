#include <memory>
struct Holder { std::unique_ptr<int> p; };
int use(const Holder *h) { (void)h; return 0; }
