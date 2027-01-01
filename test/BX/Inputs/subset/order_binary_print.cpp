// trap: evaluation order -- two operands of `-` that both print.
#include <print>

int say(int a) {
    std::print("say{} ", a);
    return a;
}

int main() {
    const int s = say(1) - say(2);
    std::println("{}", s);
    return 0;
}
