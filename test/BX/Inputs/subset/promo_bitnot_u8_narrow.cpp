// trap: integer promotion -- `~x` narrowed back to uint8_t: promote, complement, truncate (254).
#include <cstdint>
#include <cstdio>

int main() {
    uint8_t x = 1;
    uint8_t y = ~x;
    std::printf("%d\n", static_cast<int>(y));
    return 0;
}
