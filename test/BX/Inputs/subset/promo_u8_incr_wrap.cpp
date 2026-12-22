// trap: integer promotion -- `++` / `--` / `+=` on a uint8_t wrap modulo 256 through int.
#include <cstdint>
#include <print>

int main() {
    uint8_t a = 255;
    ++a;
    uint8_t b = 0;
    --b;
    a += 3;
    std::println("{} {}", static_cast<int>(a), static_cast<int>(b));
    return 0;
}
