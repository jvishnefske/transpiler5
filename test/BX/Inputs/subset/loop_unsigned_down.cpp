// trap: conversions -- `while (n-- > 0)` on an unsigned leaves n at UINT_MAX.
#include <cstdio>

int main() {
    unsigned n = 3;
    int steps = 0;
    while (n-- > 0) {
        steps += 1;
    }
    std::printf("%d %u\n", steps, n);
    return 0;
}
