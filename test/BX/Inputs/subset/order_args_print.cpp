// trap: evaluation order -- two arguments that both print.
#include <cstdio>

int say(int a) {
    std::printf("say%d ", a);
    return a;
}

int pair(int a, int b) {
    return a * 10 + b;
}

int main() {
    std::printf("%d\n", pair(say(1), say(2)));
    return 0;
}
