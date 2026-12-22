// trap: bounds -- p[2] past the end of the allocation is undefined in C++; Rust panics.
#include <vector>
#include <print>

int at(const int* p, std::size_t i) {
    return p[i];
}

int main() {
    std::vector v = {1, 2, 3};
    std::println("{}", at(v.data() + 1, 2));
    return 0;
}
