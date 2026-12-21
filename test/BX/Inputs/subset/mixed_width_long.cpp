// trap: mixed width -- int widened to long long before the add; unsigned widened without sign extension.
#include <cstdio>

int main() {
    int a = 2000000000;
    long long w = a;
    long long s = w + a;
    unsigned u = 4000000000u;
    long long t = u + w;
    std::printf("%lld %lld\n", s, t);
    return 0;
}
