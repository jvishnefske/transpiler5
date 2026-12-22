// trap: evaluation order -- `?:` evaluates only the chosen arm.
#include <cstdio>

int say(int a) {
    std::printf("say%d ", a);
    return a;
}

int main() {
    const int c = 1;
    const int r = c > 0 ? say(1) : say(2);
    std::printf("%d\n", r);
    return 0;
}
