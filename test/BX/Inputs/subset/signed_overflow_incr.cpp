// trap: signed overflow -- ++ at INT_MAX is undefined in C++; Rust panics with overflow checks on.
#include <print>

int main() {
    int a = 2147483647;
    ++a;
    std::println("{}", a);
    return 0;
}
