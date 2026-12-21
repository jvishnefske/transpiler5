// trap: uninitialized -- aggregate initialization that omits a member (value-initialized to 0 in C++).
#include <cstdio>

struct P {
    int x;
    int y;
};

int main() {
    P p = {1};
    std::printf("%d\n", p.x + p.y);
    return 0;
}
