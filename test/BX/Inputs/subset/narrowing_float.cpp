// trap: narrowing -- double -> int truncates toward zero; int -> double; in-range values only.
#include <print>

int main() {
    double d = -2.75;
    int i = d;
    unsigned u = 3.99;
    double back = i;
    long long big = 1e15;
    std::println("{} {} {:.1f} {}", i, u, back, big);
    return 0;
}
