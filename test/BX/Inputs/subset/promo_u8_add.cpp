// trap: integer promotion -- uint8_t + uint8_t is an int (300); only the narrowing store wraps (44).
#include <cstdint>
#include <cstdio>

int main() {
    uint8_t a = 200;
    uint8_t b = 100;
    int wide = a + b;
    uint8_t narrow = a + b;
    std::printf("%d %d\n", wide, static_cast<int>(narrow));
    return 0;
}
