// trap: conversions -- bool + bool is an int (2); `&` and `^` on bools.
#include <print>

int main() {
    bool a = true;
    bool b = true;
    int s = a + b;
    bool x = a & b;
    bool y = a ^ b;
    std::println("{} {} {}", s, static_cast<int>(x), static_cast<int>(y));
    return 0;
}
