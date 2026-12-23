// trap: aliasing -- an element by `int&` and its vector by `const&` in the same call.
#include <print>
#include <vector>

void add(int& a, const std::vector<int>& v) {
    a += v[0];
    a += v[0];
}

int main() {
    std::vector v = {1, 2};
    add(v[0], v);
    std::println("{}", v[0]);
    return 0;
}
