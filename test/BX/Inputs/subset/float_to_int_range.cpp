// trap: narrowing -- double -> int out of range is undefined in C++; Rust saturates.
#include <cstdio>

int conv(double x) {
    return static_cast<int>(x);
}

int main() {
    std::printf("%d\n", conv(3e10));
    return 0;
}
