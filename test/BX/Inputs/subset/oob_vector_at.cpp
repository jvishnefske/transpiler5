// trap: bounds -- v.at(i) throws; the subset has operator[] only.
#include <vector>
#include <print>

int main() {
    std::vector v = {1, 2, 3};
    std::println("{}", v.at(1));
    return 0;
}
