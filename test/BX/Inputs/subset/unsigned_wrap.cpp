// trap: unsigned arithmetic -- wraps by definition in C++; the Rust must wrap too, never panic.
#include <print>

int main() {
    unsigned a = 4000000000u;
    unsigned b = a + a;
    unsigned c = 0u - 1u;
    unsigned d = a * 3u;
    unsigned long long e = 0ULL - 1ULL;
    std::println("{} {} {} {}", b, c, d, e);
    return 0;
}
