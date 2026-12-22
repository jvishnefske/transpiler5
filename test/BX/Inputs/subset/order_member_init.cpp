// trap: evaluation order -- aggregate initializers that both print.
#include <print>

int say(int a) {
    std::print("say{} ", a);
    return a;
}

struct P {
    int x;
    int y;
};

int main() {
    const P p = {say(1), say(2)};
    std::println("{}", p.x + p.y);
    return 0;
}
