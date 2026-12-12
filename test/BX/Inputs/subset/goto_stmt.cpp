// trap: control flow -- goto and a label.
#include <cstdio>

int main() {
    int i = 0;
again:
    i += 1;
    if (i < 3) {
        goto again;
    }
    std::printf("%d\n", i);
    return 0;
}
