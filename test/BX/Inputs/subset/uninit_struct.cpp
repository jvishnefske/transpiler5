// trap: uninitialized -- a default-initialized aggregate, assigned member by member.
#include <print>

struct P {
    int x;
    int y;
};

int main() {
    P p;
    p.x = 1;
    p.y = 2;
    std::println("{}", p.x + p.y);
    return 0;
}
