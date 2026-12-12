// trap: uninitialized -- default member initializers.
#include <cstdio>

struct P {
    int x = 3;
    int y = 4;
};

int main() {
    P p;
    std::printf("%d\n", p.x + p.y);
    return 0;
}
