// trap: evaluation order -- two arguments that both print.
#include <print>

int say(int a) {
    std::print("say{} ", a);
    return a;
}

int pair(int a, int b) {
    return a * 10 + b;
}

int main() {
    std::println("{}", pair(say(1), say(2)));
    return 0;
}
