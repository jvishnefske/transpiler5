// trap: null -- a literal nullptr argument.
#include <cstdio>

int get(const int* p, int n) {
    if (n == 0) {
        return -1;
    }
    return p[0];
}

int main() {
    std::printf("%d\n", get(nullptr, 0));
    return 0;
}
