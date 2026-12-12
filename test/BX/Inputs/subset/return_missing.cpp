// trap: uninitialized -- a function that can flow off its end (undefined in C++).
#include <cstdio>

int f(int a) {
    if (a > 0) {
        return 1;
    }
}

int main() {
    std::printf("%d\n", f(1));
    return 0;
}
