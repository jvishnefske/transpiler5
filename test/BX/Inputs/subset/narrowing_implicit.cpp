// trap: narrowing -- implicit long long -> int, int -> unsigned char / short, -1 -> unsigned are modular.
#include <cstdio>

int main() {
    long long big = 5000000000LL;
    int n = big;
    unsigned char c = 300;
    short s = 70000;
    unsigned u = -1;
    std::printf("%d %d %d %u\n", n, static_cast<int>(c), static_cast<int>(s), u);
    return 0;
}
