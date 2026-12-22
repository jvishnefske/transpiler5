// trap: conversions -- int -> bool is `!= 0`, bool -> int is 0/1, `if (n)` and `!n` test against zero.
#include <print>

int main() {
    int n = 2;
    bool b = n;
    int back = b;
    if (n) {
        back += 10;
    }
    bool c = !n;
    std::println("{} {}", back, static_cast<int>(c));
    return 0;
}
