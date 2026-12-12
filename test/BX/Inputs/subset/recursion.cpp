// trap: control flow -- plain recursion.
#include <cstdio>

int fact(int n) {
    if (n <= 1) {
        return 1;
    }
    return n * fact(n - 1);
}

int main() {
    std::printf("%d\n", fact(10));
    return 0;
}
