#include <memory>
#include <map>
void use(void) { std::map<int, std::unique_ptr<int>> m; }
