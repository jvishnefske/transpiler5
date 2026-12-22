// trap: moved-from -- reading a vector after std::move (valid but unspecified in C++, a compile error in Rust).
#include <cstdio>
#include <utility>
#include <vector>

int main() {
    std::vector<int> v = {1, 2};
    std::vector<int> w = std::move(v);
    std::printf("%zu %zu\n", w.size(), v.size());
    return 0;
}
