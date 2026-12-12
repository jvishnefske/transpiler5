// trap: evaluation order -- `v[0] = grow(v)`: the call reallocates the vector the target indexes.
#include <cstdio>
#include <vector>

int grow(std::vector<int>& v) {
    v.push_back(7);
    return 5;
}

int main() {
    std::vector<int> v = {1, 2};
    v[0] = grow(v);
    std::printf("%d %zu\n", v[0], v.size());
    return 0;
}
