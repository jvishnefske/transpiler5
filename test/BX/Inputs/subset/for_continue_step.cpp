// trap: control flow -- `continue` in a `for` with a step: the step still runs. Scylla looped forever (R-FOR-CONTINUE).
#include <cstdio>

int main() {
    int s = 0;
    for (int i = 0; i < 10; i += 2) {
        if (i == 4) {
            continue;
        }
        s += i;
    }
    std::printf("%d\n", s);
    return 0;
}
