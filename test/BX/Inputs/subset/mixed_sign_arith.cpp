// trap: mixed signedness -- int op unsigned is computed in unsigned and wraps.
#include <cstdio>

int main() {
    int a = -1;
    unsigned b = 1;
    long long c = a + b;
    long long d = a * b;
    unsigned e = b - 2;
    std::printf("%lld %lld %u\n", c, d, e);
    return 0;
}
