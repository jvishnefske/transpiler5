// trap: evaluation order -- `x += f(x)` where f modifies x.
#include <cstdio>

int bump(int& x) {
    x += 10;
    return 1;
}

int main() {
    int x = 1;
    x += bump(x);
    std::printf("%d\n", x);
    return 0;
}
