// trap: dangling -- a function returning the address of a local.
#include <cstdio>

const int* local() {
    int x = 5;
    return &x;
}

int main() {
    std::printf("%d\n", *local());
    return 0;
}
