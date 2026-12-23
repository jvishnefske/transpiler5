// trap: division -- INT_MIN / -1 is undefined in C++; Rust panics.
#include <print>

int quot(int a, int b) {
    return a / b;
}

int main() {
    std::println("{}", quot(-2147483647 - 1, -1));
    return 0;
}
