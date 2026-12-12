// trap: bounds -- a C array local.
#include <cstdio>

int main() {
    int a[3] = {1, 2, 3};
    std::printf("%d\n", a[1]);
    return 0;
}
