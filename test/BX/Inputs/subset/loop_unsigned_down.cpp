// trap: conversions -- `while (n-- > 0)` on an unsigned leaves n at UINT_MAX.
#include <print>

int main() {
    unsigned n = 3;
    int steps = 0;
    while (n-- > 0) {
        steps += 1;
    }
    std::println("{} {}", steps, n);
    return 0;
}
