// trap: division -- floating division by zero is inf / -inf on both sides (IEEE 754), printed alike.
#include <print>

double quot(double a, double b) {
    return a / b;
}

int main() {
    std::println("{:.1f} {:.1f}", quot(1.0, 0.0), quot(-1.0, 0.0));
    return 0;
}
