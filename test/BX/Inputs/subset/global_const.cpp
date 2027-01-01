// trap: state -- a namespace-scope scalar constant is in the subset (a Rust `const`).
#include <print>

const int limit = 3;

int main() {
    std::println("{}", limit * 2);
    return 0;
}
