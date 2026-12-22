// trap: switch -- a case that falls through into the next.
#include <print>

int kind(int x) {
    int r = 0;
    switch (x) {
    case 1:
        r += 1;
    case 2:
        r += 2;
        break;
    default:
        r = 9;
    }
    return r;
}

int main() {
    std::println("{} {} {}", kind(1), kind(2), kind(3));
    return 0;
}
