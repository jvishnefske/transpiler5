// trap: evaluation order -- `v[0] = grow(v)`: the call reallocates the vector the target indexes.
#include <vector>
#include <print>

int grow(std::vector<int>& v) {
    v.push_back(7);
    return 5;
}

int main() {
    std::vector v = {1, 2};
    v[0] = grow(v);
    std::println("{} {}", v[0], v.size());
    return 0;
}
