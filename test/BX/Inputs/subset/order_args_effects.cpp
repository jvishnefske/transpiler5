// trap: evaluation order -- two arguments that both modify one variable: C++ leaves the order unspecified.
#include <print>

int inc(int& x) {
    x += 1;
    return x;
}

int pair(int a, int b) {
    return a * 10 + b;
}

int main() {
    int x = 0;
    std::println("{}", pair(inc(x), inc(x)));
    return 0;
}
