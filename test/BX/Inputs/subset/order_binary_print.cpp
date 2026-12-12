// trap: evaluation order -- two operands of `-` that both print.
#include <cstdio>

int say(int a) {
    std::printf("say%d ", a);
    return a;
}

int main() {
    const int s = say(1) - say(2);
    std::printf("%d\n", s);
    return 0;
}
