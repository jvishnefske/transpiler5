// trap: signed overflow -- 65536 * 65536 in int is undefined in C++; Rust panics with overflow checks on.
#include <print>

int sq(int a) {
    return a * a;
}

int main() {
    std::println("{}", sq(65536));
    return 0;
}
