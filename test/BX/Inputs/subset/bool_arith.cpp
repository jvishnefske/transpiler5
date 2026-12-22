// trap: conversions -- bool + bool is an int (2); `&` and `^` on bools.
#include <cstdio>

int main() {
    bool a = true;
    bool b = true;
    int s = a + b;
    bool x = a & b;
    bool y = a ^ b;
    std::printf("%d %d %d\n", s, static_cast<int>(x), static_cast<int>(y));
    return 0;
}
