// trap: bounds -- v[3] on three elements is undefined in C++; Rust panics.
#include <cstdio>
#include <vector>

int at(const std::vector<int>& v, std::size_t i) {
    return v[i];
}

int main() {
    std::vector<int> v = {1, 2, 3};
    std::printf("%d\n", at(v, 3));
    return 0;
}
