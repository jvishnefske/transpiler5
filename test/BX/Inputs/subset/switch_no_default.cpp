// trap: switch -- no default: C++ falls out of the switch. Scylla emitted a panicking match (R-SWITCH-DEFAULT).
#include <cstdio>

int kind(int x) {
    int r = 0;
    switch (x) {
    case 1:
        r = 10;
        break;
    case 2:
        r = 20;
        break;
    }
    return r;
}

int main() {
    std::printf("%d %d\n", kind(1), kind(7));
    return 0;
}
