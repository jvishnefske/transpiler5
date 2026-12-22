// trap: uninitialized -- a declaration without an initializer, assigned before use.
#include <cstdio>

int main() {
    int x;
    x = 5;
    std::printf("%d\n", x);
    return 0;
}
