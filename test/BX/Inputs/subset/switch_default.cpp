// trap: switch -- every case returns and there is a default.
#include <cstdio>

int kind(int x) {
    switch (x) {
    case 1:
        return 10;
    default:
        return 0;
    }
}

int main() {
    std::printf("%d %d\n", kind(1), kind(7));
    return 0;
}
