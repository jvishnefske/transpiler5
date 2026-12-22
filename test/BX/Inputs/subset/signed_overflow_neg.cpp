// trap: signed overflow -- -INT_MIN is undefined in C++; Rust panics with overflow checks on.
#include <cstdio>

int neg(int a) {
    return -a;
}

int main() {
    std::printf("%d\n", neg(-2147483647 - 1));
    return 0;
}
