// trap: control flow -- a throw-expression.
#include <cstdio>
#include <stdexcept>

int f(int a) {
    if (a > 0) {
        throw std::runtime_error("x");
    }
    return a;
}

int main() {
    std::printf("%d\n", f(0));
    return 0;
}
