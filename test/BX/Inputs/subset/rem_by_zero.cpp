// trap: division -- integer remainder by zero is undefined in C++ and panics
// in Rust, so a zero divisor is guarded before the remainder (the defined
// form); the Rust-side panic is pinned by rs_unsigned_div_by_zero.rs and
// rs_div_by_zero.rs.
#include <cstdio>

int rem(int a, int b) {
    if (b == 0) {
        return 0;
    }
    return a % b;
}

int main() {
    std::printf("%d %d\n", rem(7, 0), rem(7, 2));
    return 0;
}
