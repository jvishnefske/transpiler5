// trap: integer promotion -- int8_t `>>` is arithmetic in int, and `-(-128)` narrowed back is -128.
#include <cstdint>
#include <cstdio>

int main() {
    int8_t a = -128;
    int r = a >> 1;
    int8_t m = -a;
    std::printf("%d %d\n", r, static_cast<int>(m));
    return 0;
}
