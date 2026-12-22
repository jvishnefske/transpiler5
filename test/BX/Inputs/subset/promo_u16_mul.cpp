// trap: integer promotion -- uint16_t * uint16_t is computed in int (180000) and wraps only when narrowed.
#include <cstdint>
#include <cstdio>

int main() {
    uint16_t a = 60000;
    uint16_t b = 3;
    unsigned wide = a * b;
    uint16_t narrow = a * b;
    std::printf("%u %d\n", wide, static_cast<int>(narrow));
    return 0;
}
