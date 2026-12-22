// trap: uninitialized -- std::vector<int>(3) value-initializes its elements.
#include <print>
#include <vector>

int main() {
    std::vector<int> v(3);
    std::println("{} {}", v[1], v.size());
    return 0;
}
