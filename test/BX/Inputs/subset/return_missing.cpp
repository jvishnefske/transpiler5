// trap: uninitialized -- a function that can reach its end without a return
// (flowing off the end is undefined in C++). Here the end is an explicit
// std::abort(), so the program is defined, but the checker still sees a non-
// void function whose body ends without a return statement and refuses it.
#include <cstdio>
#include <cstdlib>

int f(int a) {
    if (a > 0) {
        return 1;
    }
    std::abort();
}

int main() {
    std::printf("%d\n", f(1));
    return 0;
}
