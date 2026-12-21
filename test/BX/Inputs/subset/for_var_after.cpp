// trap: control flow -- a loop variable declared outside the `for` and read after it.
#include <cstdio>

int main() {
    int i = 0;
    for (i = 0; i < 3; ++i) {
        // the loop only advances i
    }
    std::printf("%d\n", i);
    return 0;
}
