// trap: scopes -- an inner block redeclares a name.
#include <print>

int main() {
    int a = 1;
    {
        int a = 2;
        a += 1;
        std::print("{} ", a);
    }
    std::println("{}", a);
    return 0;
}
