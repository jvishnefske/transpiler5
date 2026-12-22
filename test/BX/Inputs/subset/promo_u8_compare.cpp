// trap: integer promotion -- uint8_t 200 and int8_t -56 compare as ints: not equal, and -56 < 200.
#include <cstdint>
#include <print>

int main() {
    uint8_t a = 200;
    int8_t b = -56;
    bool eq = a == b;
    bool lt = b < a;
    std::println("{} {}", static_cast<int>(eq), static_cast<int>(lt));
    return 0;
}
