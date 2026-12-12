// trap: signed overflow -- 65536 * 65536 in int is undefined in C++; Rust panics with overflow checks on.
#include <cstdio>

int sq(int a) {
    return a * a;
}

int main() {
    std::printf("%d\n", sq(65536));
    return 0;
}
