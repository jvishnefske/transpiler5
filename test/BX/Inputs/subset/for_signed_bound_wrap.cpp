// trap: control flow -- an unsigned char loop counter.
#include <cstdio>

int main() {
    int s = 0;
    for (unsigned char i = 250; i < 255; ++i) {
        s += 1;
    }
    std::printf("%d\n", s);
    return 0;
}
