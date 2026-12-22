// trap: syntax -- the comma operator.
#include <cstdio>

int main() {
    int a = 1;
    int b = (a += 2, a * 2);
    std::printf("%d\n", b);
    return 0;
}
