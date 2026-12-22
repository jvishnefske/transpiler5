// trap: switch -- every case returns and there is a default.
#include <print>

int kind(int x) {
    switch (x) {
    case 1:
        return 10;
    default:
        return 0;
    }
}

int main() {
    std::println("{} {}", kind(1), kind(7));
    return 0;
}
