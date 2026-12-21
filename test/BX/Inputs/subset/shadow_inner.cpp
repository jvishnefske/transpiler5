// trap: scopes -- an inner block redeclares a name.
#include <cstdio>

int main() {
    int a = 1;
    {
        int a = 2;
        a += 1;
        std::printf("%d ", a);
    }
    std::printf("%d\n", a);
    return 0;
}
