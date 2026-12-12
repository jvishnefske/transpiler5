// trap: scopes -- `int a = a + 1;` reads the NEW, uninitialized a in C++ (Rust would read the outer one).
#include <cstdio>

int main() {
    int a = 1;
    {
        int a = a + 1;
        std::printf("%d\n", a);
    }
    return 0;
}
