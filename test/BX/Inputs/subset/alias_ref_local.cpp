// trap: aliasing -- a reference local: a second name for a variable.
#include <print>

int main() {
    int a = 1;
    int& r = a;
    r = 2;
    std::println("{}", a);
    return 0;
}
