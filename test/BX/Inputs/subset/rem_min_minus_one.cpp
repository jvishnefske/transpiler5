// trap: division -- INT_MIN % -1 is undefined in C++; Rust panics.
#include <cstdio>

int rem(int a, int b) {
    return a % b;
}

int main() {
    std::printf("%d\n", rem(-2147483647 - 1, -1));
    return 0;
}
