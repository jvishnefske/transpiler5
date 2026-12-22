// trap: integer promotion -- `~x` narrowed back to uint8_t: promote, complement, truncate (254).
#include <cstdint>
#include <print>

int main() {
    uint8_t x = 1;
    uint8_t y = ~x;
    std::println("{}", static_cast<int>(y));
    return 0;
}
