// trap: division -- integer division by zero is undefined in C++; Rust panics.
#include <cstdio>

int div(int a, int b) {
    return a / b;
}

int main() {
    std::printf("%d\n", div(7, 0));
    return 0;
}
