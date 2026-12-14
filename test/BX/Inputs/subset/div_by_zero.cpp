// trap: division -- integer division by zero is undefined in C++ and panics
// in Rust, so a zero divisor is guarded before the division (the defined
// form); the panic itself is pinned from the Rust side by rs_div_by_zero.rs.
#include <cstdio>

int div(int a, int b) {
    if (b == 0) {
        return 0;
    }
    return a / b;
}

int main() {
    std::printf("%d %d\n", div(7, 0), div(7, 2));
    return 0;
}
