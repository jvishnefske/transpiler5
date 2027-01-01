// trap: syntax -- assignment used as a value, and chained assignment.
#include <print>

int main() {
    int a = 1;
    int b = 2;
    int c = (a = b) + 1;
    a = b = 7;
    std::println("{} {} {}", a, b, c);
    return 0;
}
