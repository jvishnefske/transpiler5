// trap: uninitialized -- a constructor that leaves a member uninitialized.
#include <cstdio>

struct P {
    int x;
    int y;
    P(int a) : x(a) {}
};

int main() {
    P p(1);
    p.y = 2;
    std::printf("%d\n", p.x + p.y);
    return 0;
}
