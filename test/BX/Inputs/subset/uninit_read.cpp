// trap: uninitialized -- a scalar declared without an initializer and
// assigned on every path before the read; the subset refuses the declaration,
// which is what keeps the one-path assignment (an uninitialized read) out.
#include <print>

int pick(bool c) {
    int x;
    if (c) {
        x = 5;
    } else {
        x = 0;
    }
    return x;
}

int main() {
    std::println("{}", pick(true));
    return 0;
}
