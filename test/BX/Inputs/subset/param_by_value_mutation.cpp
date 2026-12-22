// trap: value semantics -- a by-value vector parameter is the callee's own copy.
#include <vector>
#include <print>

std::size_t grow(std::vector<int> v) {
    v.push_back(1);
    return v.size();
}

int main() {
    std::vector v = {1, 2};
    const std::size_t n = grow(v);
    std::println("{} {}", n, v.size());
    return 0;
}
