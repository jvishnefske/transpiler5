// trap: state -- a namespace-scope scalar constant is in the subset (a Rust `const`).
#include <cstdio>

const int limit = 3;

int main() {
    std::printf("%d\n", limit * 2);
    return 0;
}
