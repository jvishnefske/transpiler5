// trap: control flow -- an unsigned char loop counter.
#include <print>

int main() {
    int s = 0;
    for (unsigned char i = 250; i < 255; ++i) {
        s += 1;
    }
    std::println("{}", s);
    return 0;
}
