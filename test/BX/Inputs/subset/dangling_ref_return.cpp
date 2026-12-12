// trap: dangling -- a function returning a reference to its parameter, bound to a temporary.
#include <cstdio>

const int& pick(const int& a) {
    return a;
}

int main() {
    const int& r = pick(5);
    std::printf("%d\n", r);
    return 0;
}
