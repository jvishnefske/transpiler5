// trap: narrowing -- double -> int out of range is undefined in C++; Rust saturates.
#include <print>

int conv(double x) {
    return static_cast<int>(x);
}

int main() {
    std::println("{}", conv(3e10));
    return 0;
}
