// trap: mixed signedness -- `-7 / 2u` and `-7 % 2u` are unsigned division of 4294967289.
#include <cstdio>

int main() {
    int a = -7;
    unsigned b = 2;
    unsigned q = a / b;
    int r = a % b;
    std::printf("%u %d\n", q, r);
    return 0;
}
