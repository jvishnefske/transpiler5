// trap: state -- a constant initialized by a function call (dynamic initialization).
#include <print>

int compute() {
    return 5;
}

const int k = compute();

int main() {
    std::println("{}", k);
    return 0;
}
