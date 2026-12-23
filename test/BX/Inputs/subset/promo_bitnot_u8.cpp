// trap: integer promotion -- `~x` on a uint8_t is computed in int (-2), not in u8 (254); Scylla's R-PROMO miscompile.
#include <print>
#include <cstdint>

int f(uint8_t x) {
    return ~x;
}

int main() {
    std::println("{}", f(1));
    return 0;
}
