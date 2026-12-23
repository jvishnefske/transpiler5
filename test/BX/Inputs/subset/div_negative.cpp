// trap: division -- `/` truncates toward zero and `%` takes the dividend's sign, on both sides.
#include <print>

int main() {
    int a = -7;
    int b = 2;
    std::println("{} {} {} {}", a / b, a % b, 7 / -2, 7 % -2);
    return 0;
}
