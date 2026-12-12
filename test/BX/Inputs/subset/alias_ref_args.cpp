// trap: aliasing -- one variable passed as `int&` and as `const int&` in the same call.
#include <cstdio>

void both(int& a, const int& b) {
    a += b;
    a += b;
}

int main() {
    int n = 1;
    both(n, n);
    std::printf("%d\n", n);
    return 0;
}
