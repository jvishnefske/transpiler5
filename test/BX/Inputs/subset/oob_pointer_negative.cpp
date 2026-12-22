// trap: bounds -- a negative pointer index.
#include <vector>
#include <print>

int at(const int* p, int i) {
    return p[i];
}

int main() {
    std::vector v = {1, 2, 3};
    std::println("{}", at(v.data() + 1, -1));
    return 0;
}
