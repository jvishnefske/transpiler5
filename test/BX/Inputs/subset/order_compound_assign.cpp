// trap: evaluation order -- `x += f(x)` where f modifies x.
#include <print>

int bump(int& x) {
    x += 10;
    return 1;
}

int main() {
    int x = 1;
    x += bump(x);
    std::println("{}", x);
    return 0;
}
