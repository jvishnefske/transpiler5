// trap: uninitialized -- a scalar assigned on one path only, then read.
#include <cstdio>

int pick(bool c) {
    int x;
    if (c) {
        x = 5;
    }
    return x;
}

int main() {
    std::printf("%d\n", pick(true));
    return 0;
}
