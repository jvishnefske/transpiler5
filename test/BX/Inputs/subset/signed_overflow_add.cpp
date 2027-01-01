// trap: signed overflow -- INT_MAX + 1 is undefined in C++; Rust panics with overflow checks on.
#include <print>

int top(int a) {
    return a + 1;
}

int main() {
    std::println("{}", top(2147483647));
    return 0;
}
