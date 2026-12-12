// trap: evaluation order -- `&&` and `||` short-circuit left to right on both sides.
#include <cstdio>

bool note(int a) {
    std::printf("note%d ", a);
    return a > 1;
}

int main() {
    const bool r = note(1) && note(2);
    const bool s = note(3) || note(4);
    std::printf("%d %d\n", static_cast<int>(r), static_cast<int>(s));
    return 0;
}
