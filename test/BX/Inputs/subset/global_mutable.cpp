// trap: state -- a written global. Scylla emits `static mut` (R-GLOBAL-MUT).
#include <cstdio>

int counter = 0;

void bump() {
    counter += 1;
}

int main() {
    bump();
    bump();
    std::printf("%d\n", counter);
    return 0;
}
