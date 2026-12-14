// trap: shifts -- a shift by the type's width is undefined in C++ and panics
// in Rust with overflow checks on, so the count is guarded below the width
// (the defined form); the panic is pinned from the Rust side by
// rs_shift_by_width.rs.
#include <cstdio>

unsigned shl(unsigned a, unsigned s) {
    if (s >= 32u) {
        return 0u;
    }
    return a << s;
}

int main() {
    std::printf("%u %u\n", shl(1u, 32u), shl(1u, 31u));
    return 0;
}
