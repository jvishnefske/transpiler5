// trap: signed overflow -- INT_MAX + 1 is undefined in C++; Rust panics with overflow checks on.
#include <cstdio>

int top(int a) {
    return a + 1;
}

int main() {
    std::printf("%d\n", top(2147483647));
    return 0;
}
