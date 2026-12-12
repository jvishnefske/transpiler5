// trap: aliasing -- a reference local: a second name for a variable.
#include <cstdio>

int main() {
    int a = 1;
    int& r = a;
    r = 2;
    std::printf("%d\n", a);
    return 0;
}
