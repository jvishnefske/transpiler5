// trap: state -- a function-local `static const` scalar.
#include <cstdio>

int get() {
    static const int k = 7;
    return k;
}

int main() {
    std::printf("%d\n", get());
    return 0;
}
