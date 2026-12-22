// trap: control flow -- a throw-expression.
#include <stdexcept>
#include <print>

int f(int a) {
    if (a > 0) {
        throw std::runtime_error("x");
    }
    return a;
}

int main() {
    std::println("{}", f(0));
    return 0;
}
