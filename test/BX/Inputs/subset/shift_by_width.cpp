// trap: shifts -- a shift by the type's width is undefined in C++; Rust panics with overflow checks on.
#include <cstdio>

unsigned shl(unsigned a, unsigned s) {
    return a << s;
}

int main() {
    std::printf("%u\n", shl(1u, 32u));
    return 0;
}
