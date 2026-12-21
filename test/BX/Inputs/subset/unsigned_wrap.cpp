// trap: unsigned arithmetic -- wraps by definition in C++; the Rust must wrap too, never panic.
#include <cstdio>

int main() {
    unsigned a = 4000000000u;
    unsigned b = a + a;
    unsigned c = 0u - 1u;
    unsigned d = a * 3u;
    unsigned long long e = 0ull - 1ull;
    std::printf("%u %u %u %llu\n", b, c, d, e);
    return 0;
}
