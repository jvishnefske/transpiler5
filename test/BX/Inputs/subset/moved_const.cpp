// trap: moved-from -- std::move of a const object silently copies.
#include <cstdio>
#include <utility>
#include <vector>

int main() {
    const std::vector<int> v = {1, 2};
    std::vector<int> w = std::move(v);
    w.push_back(3);
    std::printf("%zu %zu\n", w.size(), v.size());
    return 0;
}
