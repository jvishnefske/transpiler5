// trap: state -- a constant array at namespace scope: no array type in the subset.
#include <cstdio>

const int table[3] = {1, 2, 3};

int main() {
    std::printf("%d\n", table[1]);
    return 0;
}
