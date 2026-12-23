// trap: evaluation order -- `?:` evaluates only the chosen arm.
#include <print>

int say(int a) {
    std::print("say{} ", a);
    return a;
}

int main() {
    const int c = 1;
    const int r = c > 0 ? say(1) : say(2);
    std::println("{}", r);
    return 0;
}
