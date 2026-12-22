// trap: signed overflow -- ++ at INT_MAX is undefined in C++; Rust panics with overflow checks on.
#include <cstdio>

int main() {
    int a = 2147483647;
    ++a;
    std::printf("%d\n", a);
    return 0;
}
