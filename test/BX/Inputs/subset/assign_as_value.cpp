// trap: syntax -- assignment used as a value, and chained assignment.
#include <cstdio>

int main() {
    int a = 1;
    int b = 2;
    int c = (a = b) + 1;
    a = b = 7;
    std::printf("%d %d %d\n", a, b, c);
    return 0;
}
