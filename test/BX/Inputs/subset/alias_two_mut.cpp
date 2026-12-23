// trap: aliasing -- one variable passed twice by `int&`.
#include <print>

void swap2(int& a, int& b) {
    const int t = a;
    a = b;
    b = t;
}

int main() {
    int n = 1;
    swap2(n, n);
    std::println("{}", n);
    return 0;
}
