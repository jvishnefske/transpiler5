// trap: shifts -- a negative shift count is undefined in C++; Rust panics with overflow checks on.
#include <cstdio>

int shr(int a, int s) {
    return a >> s;
}

int main() {
    std::printf("%d\n", shr(16, -1));
    return 0;
}
