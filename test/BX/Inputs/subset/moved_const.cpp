// trap: moved-from -- std::move of a const object silently copies.
#include <utility>
#include <vector>
#include <print>

int main() {
    const std::vector v = {1, 2};
    std::vector<int> w = std::move(v);
    w.push_back(3);
    std::println("{} {}", w.size(), v.size());
    return 0;
}
