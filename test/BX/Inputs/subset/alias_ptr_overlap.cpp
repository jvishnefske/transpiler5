// trap: aliasing -- overlapping source and destination pointers into one vector.
#include <cstdio>
#include <vector>

void copy(int* dst, const int* src, std::size_t n) {
    for (std::size_t i = 0; i < n; ++i) {
        dst[i] = src[i];
    }
}

int main() {
    std::vector<int> v = {1, 2, 3, 4};
    copy(v.data() + 1, v.data(), 3);
    std::printf("%d %d %d %d\n", v[0], v[1], v[2], v[3]);
    return 0;
}
