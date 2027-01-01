// trap: state -- a constant array at namespace scope: no array type in the subset.
#include <print>

const int table[3] = {1, 2, 3};

int main() {
    std::println("{}", table[1]);
    return 0;
}
