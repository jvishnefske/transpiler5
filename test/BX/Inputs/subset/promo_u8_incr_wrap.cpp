// trap: integer promotion -- `++` / `--` / `+=` on a uint8_t wrap modulo 256 through int.
#include <cstdint>
#include <cstdio>

int main() {
    uint8_t a = 255;
    ++a;
    uint8_t b = 0;
    --b;
    a += 3;
    std::printf("%d %d\n", static_cast<int>(a), static_cast<int>(b));
    return 0;
}
