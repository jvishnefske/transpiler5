// trap: state -- a written global. Scylla emits `static mut` (R-GLOBAL-MUT).
#include <print>

int counter = 0;

void bump() {
    counter += 1;
}

int main() {
    bump();
    bump();
    std::println("{}", counter);
    return 0;
}
