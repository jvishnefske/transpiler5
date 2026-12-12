// trap: value semantics -- a copy is independent of its source on both sides.
#include <cstdio>
#include <vector>

int main() {
    std::vector<int> v = {1, 2};
    std::vector<int> w = v;
    w.push_back(3);
    v[0] = 9;
    std::printf("%zu %zu %d %d\n", v.size(), w.size(), v[0], w[0]);
    return 0;
}
