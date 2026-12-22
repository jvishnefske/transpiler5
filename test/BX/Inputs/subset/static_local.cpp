// trap: state -- a function-local `static` keeps its value across calls. charybdis's own miscompile made it a per-call local.
#include <print>

int next() {
    static int n = 0;
    n += 1;
    return n;
}

int main() {
    const int a = next();
    const int b = next();
    std::println("{} {}", a, b);
    return 0;
}
