// trap: division -- integer remainder by zero is undefined in C++; Rust panics.
#include <cstdio>

int rem(int a, int b) {
    return a % b;
}

int main() {
    std::printf("%d\n", rem(7, 0));
    return 0;
}
