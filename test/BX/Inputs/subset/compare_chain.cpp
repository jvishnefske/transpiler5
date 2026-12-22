// trap: syntax -- `1 < a < 3` compares a bool with 3; clang rejects it outright.
#include <print>

int main() {
    int a = 5;
    bool r = 1 < a < 3;
    std::println("{}", static_cast<int>(r));
    return 0;
}
