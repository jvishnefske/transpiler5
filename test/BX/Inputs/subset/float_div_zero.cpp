// trap: division -- floating division by zero is inf / -inf on both sides (IEEE 754), printed alike.
#include <cstdio>

double div(double a, double b) {
    return a / b;
}

int main() {
    std::printf("%.1f %.1f\n", div(1.0, 0.0), div(-1.0, 0.0));
    return 0;
}
