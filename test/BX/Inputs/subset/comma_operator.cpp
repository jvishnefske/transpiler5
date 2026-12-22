// trap: syntax -- the comma operator.
#include <print>

int main() {
    int a = 1;
    int b = (a += 2, a * 2);
    std::println("{}", b);
    return 0;
}
