// trap: bounds -- a C array local.
#include <print>

int main() {
    int a[3] = {1, 2, 3};
    std::println("{}", a[1]);
    return 0;
}
