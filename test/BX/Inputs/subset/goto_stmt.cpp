// trap: control flow -- goto and a label.
#include <print>

int main() {
    int i = 0;
again:
    i += 1;
    if (i < 3) {
        goto again;
    }
    std::println("{}", i);
    return 0;
}
