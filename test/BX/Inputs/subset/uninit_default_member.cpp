// trap: uninitialized -- default member initializers.
#include <print>

struct P {
    int x = 3;
    int y = 4;
};

int main() {
    P p;
    std::println("{}", p.x + p.y);
    return 0;
}
