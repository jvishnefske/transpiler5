// trap: dangling -- a by-reference closure whose captured variable is used between its calls.
#include <print>

int main() {
    int total = 0;
    auto add = [&total](int a) {
        total += a;
    };
    {
        add(1);
    }
    total += 1;
    add(2);
    std::println("{}", total);
    return 0;
}
