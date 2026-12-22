// trap: uninitialized -- std::vector<int>(3) value-initializes its elements.
#include <cstdio>
#include <vector>

int main() {
    std::vector<int> v(3);
    std::printf("%d %zu\n", v[1], v.size());
    return 0;
}
