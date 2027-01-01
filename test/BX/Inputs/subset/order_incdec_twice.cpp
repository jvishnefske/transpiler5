// trap: evaluation order -- `i++ + i++` is unsequenced.
#include <print>

int main() {
    int i = 1;
    const int a = i++ + i++;
    std::println("{} {}", a, i);
    return 0;
}
