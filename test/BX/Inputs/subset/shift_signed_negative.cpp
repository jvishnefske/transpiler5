// trap: shifts -- `-1 << 3` and `-16 >> 2` (arithmetic); two's complement on both sides.
#include <cstdio>

int shl(int a, int s) {
    return a << s;
}

int main() {
    std::printf("%d %d\n", shl(-1, 3), -16 >> 2);
    return 0;
}
