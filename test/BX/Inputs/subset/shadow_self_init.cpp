// trap: scopes -- `int a = two(a) + 1;` names the NEW a inside its own
// initializer in C++ (Rust would see the outer one). The new a is only bound
// to a reference that is never read, so the program is defined; the checker
// still refuses the self-referencing initializer.
#include <cstdio>

int two(const int& r) {
    static_cast<void>(r);
    return 2;
}

int main() {
    int a = 1;
    {
        int a = two(a) + 1;
        std::printf("%d\n", a);
    }
    return 0;
}
