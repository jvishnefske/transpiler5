// trap: state -- a function-local `static const` scalar.
#include <print>

int get() {
    static const int k = 7;
    return k;
}

int main() {
    std::println("{}", get());
    return 0;
}
