// trap: evaluation order -- aggregate initializers that both print.
#include <cstdio>

int say(int a) {
    std::printf("say%d ", a);
    return a;
}

struct P {
    int x;
    int y;
};

int main() {
    const P p = {say(1), say(2)};
    std::printf("%d\n", p.x + p.y);
    return 0;
}
