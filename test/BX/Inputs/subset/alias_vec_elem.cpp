// trap: aliasing -- an element by `int&` and its vector by `const&` in the same call.
#include <cstdio>
#include <vector>

void add(int& a, const std::vector<int>& v) {
    a += v[0];
    a += v[0];
}

int main() {
    std::vector<int> v = {1, 2};
    add(v[0], v);
    std::printf("%d\n", v[0]);
    return 0;
}
