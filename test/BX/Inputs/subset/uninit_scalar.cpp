// trap: uninitialized -- a declaration without an initializer, assigned before use.
#include <print>

int main() {
    int x;
    x = 5;
    std::println("{}", x);
    return 0;
}
