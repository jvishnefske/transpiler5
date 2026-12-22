// trap: dangling -- a by-reference closure whose captured variable is used between its calls.
#include <cstdio>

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
    std::printf("%d\n", total);
    return 0;
}
