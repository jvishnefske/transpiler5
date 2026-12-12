// trap: evaluation order -- `v[i++] += 10`: the index is evaluated ONCE. Scylla duplicated it (R-LVALUE-EFFECT).
#include <cstdio>
#include <vector>

int main() {
    std::vector<int> v = {1, 2, 3};
    std::size_t i = 0;
    v[i++] += 10;
    std::printf("%d %d %zu\n", v[0], v[1], i);
    return 0;
}
