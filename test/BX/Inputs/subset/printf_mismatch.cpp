// trap: printf -- a `%d` given a long long.
#include <cstdio>

int main() {
    long long a = 5000000000LL;
    std::printf("%d\n", a);
    return 0;
}
