// trap: null -- `if (p)`: a pointer used as a condition is a null test.
#include <print>

int get(const int* p) {
    if (p) {
        return *p;
    }
    return -1;
}

int main() {
    int x = 5;
    std::println("{}", get(&x));
    return 0;
}
