// trap: integer promotion -- a uint8_t shifts as an int: `0x81 << 1` is 258, and 2 only after narrowing.
#include <cstdint>
#include <cstdio>

int main() {
    uint8_t a = 0x81;
    int l = a << 1;
    uint8_t n = a << 1;
    int r = a >> 1;
    std::printf("%d %d %d\n", l, static_cast<int>(n), r);
    return 0;
}
