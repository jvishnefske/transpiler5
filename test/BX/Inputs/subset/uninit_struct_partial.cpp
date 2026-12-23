// trap: uninitialized -- aggregate initialization that omits a member (value-initialized to 0 in C++).
#include <print>

struct P {
    int x;
    int y;
};

int main() {
    P p = {1};
    std::println("{}", p.x + p.y);
    return 0;
}
