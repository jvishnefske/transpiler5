// trap: state -- a constant initialized by a function call (dynamic initialization).
#include <cstdio>

int compute() {
    return 5;
}

const int k = compute();

int main() {
    std::printf("%d\n", k);
    return 0;
}
