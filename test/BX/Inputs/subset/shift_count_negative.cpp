// trap: shifts -- a negative shift count is undefined in C++ and panics in
// Rust with overflow checks on, so the count is guarded into [0, 32) (the
// defined form).
#include <cstdio>

int shr(int a, int s) {
    if (s < 0 || s >= 32) {
        return 0;
    }
    return a >> s;
}

int main() {
    std::printf("%d %d\n", shr(16, -1), shr(16, 2));
    return 0;
}
