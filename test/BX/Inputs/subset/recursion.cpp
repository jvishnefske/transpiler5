// trap: control flow -- plain recursion.
#include <print>

int fact(int n) {
    if (n <= 1) {
        return 1;
    }
    return n * fact(n - 1);
}

int main() {
    std::println("{}", fact(10));
    return 0;
}
