// trap: division -- `/` truncates toward zero and `%` takes the dividend's sign, on both sides.
#include <cstdio>

int main() {
    int a = -7;
    int b = 2;
    std::printf("%d %d %d %d\n", a / b, a % b, 7 / -2, 7 % -2);
    return 0;
}
